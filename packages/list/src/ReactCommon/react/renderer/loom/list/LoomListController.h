/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

// LoomList on the renderer: one controller per list node. Rows are recycled React cells, a small pool
// per item type. The controller binds an item into a cell by evaluating the cell's binding programs over the item's
// fields (LoomListBind.h) and patching only what changed, lays the cell out on the worker (`layoutRow`) as the core
// places it, and sends everything in one commit per step. JS is not involved while scrolling: it sends data (fields),
// cells (once each) and signal writes, and hears about pool growth, values-mode assignments and the list events.
// Worker thread only, except the inbox and the cell-to-key table.

#if LOOM_RENDERER

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <folly/dynamic.h>
#include <react/renderer/core/ReactPrimitives.h>
#include <react/loom/LoomExtensions.h>

#include "LoomListBind.h"
#include "LoomListCore.h"
#include "LoomListOp.h"

namespace facebook::react::loom_list {

/** The most cells one list can have (all types together). */
constexpr size_t kMaxCells = 1024;

/** What the host publishes for one list, readable from any thread. The worker takes a snapshot at each step. */
struct HostState {
  std::atomic<double> offset{0};
  std::atomic<double> velocity{0};
  /** A finger is on the list (a drag in progress, moving or held still): the list is never at rest then. */
  std::atomic<bool> touching{false};
  std::atomic<uint32_t> seq{0};
  /** The newest offset command (set, animate or shift) sent to the host: an offset published before the host applied it is stale. */
  std::atomic<int64_t> required{-1};
  /** A step is queued: the host does not queue another until it ran. */
  std::atomic<bool> queued{false};
  /** Drag: 0 none, 1 begin, 2 move, 3 end, 4 cancel. */
  std::atomic<int> dragPhase{0};
  std::atomic<uint64_t> dragKey{0};
  /** The core's answer to a begin: 0 pending, 1 lifted along the scroll axis, 3 lifted and free on both axes (grid, masonry), 2 refused (the row is not draggable). */
  std::atomic<int> dragStatus{0};
  std::atomic<double> dragCenter{0};
  /** The lifted row's centre on the cross axis (grid and masonry hit-test both axes). */
  std::atomic<double> dragCross{0};
  /** The host's pull-to-refresh released: the core reports it as a `refresh` list event. */
  std::atomic<int> refreshPending{0};
  /** Measured UI-thread cost of apply ops, in microseconds: create, patch, attach. */
  std::atomic<float> costCreate{80};
  std::atomic<float> costPatch{20};
  std::atomic<float> costAttach{20};
  /** The per-frame UI apply budget in microseconds; 0 disables the budget. */
  std::atomic<uint32_t> budgetUs{4000};
  /**
   * The item key each cell shows, by cell slot: written by the worker on every bind, read by JS before
   * an event reaches a cell (the catch-up render). 0 while a cell shows nothing.
   */
  std::array<std::atomic<uint64_t>, kMaxCells> cellKeys{};
  /** The drag group (0: none) and the instance id JS gave this list: rows move between lists of one group. */
  std::atomic<int> group{0};
  std::atomic<int> instance{0};
  /** The row this list is dragging, for the list it is over. */
  std::atomic<uint64_t> draggedKey{0};
  /** The newest word from a host dragging a row of another list over this one. */
  struct ForeignOp {
    int op{0};
    Tag sourceTag{0};
    double size{0};
    double center{0};
    double cross{0};
  };
  std::mutex foreignMutex;
  ForeignOp foreignOp;
  std::function<void()> wake;
};

/**
 * The host props the list core writes on its view (`publishHostProps`): its scroll position, content size and rows.
 * A snapshot leaves them out: a replayed list shows its cells at viewport positions, unscrolled, until its core runs.
 */
inline bool isCoreHostProp(const std::string& key) {
  return key == "loomContentSize" || key == "loomMap" || key == "loomOffset" || key == "loomAnimateTo" ||
      key == "loomShift" || key == "loomSticky" || key == "loomRows" || key == "loomBlank";
}

/** The host side's entry point: published offsets reach the list's worker step. */
class ListInbox {
 public:
  static ListInbox& get();
  std::shared_ptr<HostState> add(Tag tag);
  void remove(Tag tag);
  /** Any thread. Stores the offset and queues one step when none is queued. */
  void publish(Tag tag, double offset, double velocity, bool touching, int64_t applied = INT64_MAX);
  void publishDrag(Tag tag, int phase, uint64_t key, double center, double cross);
  int dragStatus(Tag tag);
  int dragGroup(Tag tag);
  /** A row of list `sourceTag` is over `tag`: op 1 hover (centre and cross in `tag`'s content dip), 2 left, 3 dropped. */
  void publishForeign(Tag tag, int op, Tag sourceTag, double size, double center, double cross);
  int instanceOf(Tag tag);
  uint64_t draggedKeyOf(Tag tag);
  /** A pull-to-refresh gesture completed on the host. */
  void publishRefresh(Tag tag);
  void publishCosts(Tag tag, float create, float patch, float attach);
  void publishBudget(Tag tag, uint32_t microseconds);
  /** Any thread: the list's scroll offset in its content coordinates, or nullopt for an unknown list. */
  std::optional<double> offsetOf(Tag tag);
  /** JS thread: the key the cell in `slot` shows now (0 for none or an unknown list). */
  uint64_t cellKey(Tag tag, uint32_t slot);

 private:
  std::shared_ptr<HostState> find(Tag tag);
  std::mutex mutex_;
  std::unordered_map<Tag, std::shared_ptr<HostState>> states_;
};

class ListController {
 public:
  ListController(Tag tag, std::shared_ptr<HostState> host);
  ~ListController();

  // From the commit (worker, in the order JS wrote them).
  void configure(const std::vector<double>& words);
  void splice(const ListOp& op);
  void fields(ListOp& op);
  void templates(const ListOp& op);
  void cell(const ListOp& op);
  void signal(const ListOp& op);
  void command(const std::vector<double>& words);

  /** One step: read the host state, plan (binding and measuring rows as they are placed), emit one commit. */
  void step(loom::NodeTree& renderer);
  bool wantsStep() const {
    return dirty_;
  }
  void markDirty() {
    dirty_ = true;
  }
  Tag tag() const {
    return tag_;
  }

  /** Points the controller at the tree of the callback it runs in (null outside one). */
  void attach(loom::NodeTree* tree) {
    renderer_ = tree;
  }

  /** Tests: the cell slot bound to `key`, or -1. */
  int32_t cellOf(Key key) const;
  /** Tests: the number of binds that patched something, since the controller was created. */
  uint32_t bindCount() const {
    return bindCount_;
  }

 private:
  struct Binding {
    /** The node the binding writes: a view, or a raw text node for a text binding. */
    Tag target{0};
    bool text{false};
    /** The prop it writes (a flat style key or a prop). */
    std::string key;
    LoomPropKey propKey{0};
    uint32_t program{0};
    /** Writing it can change the cell's size (anything but a paint prop). */
    bool layout{true};
    LoomValue last;
    bool hasLast{false};
  };

  struct Cell {
    /** The `transition` id the cell's view has (`itemTransition`); a new id snaps instead of animating. */
    double transitionId{-1};
    Key transitionKey{kNoKey};
    bool live{false};
    Tag tag{0};
    uint32_t type{0};
    /** Values mode: JS renders the cell for each item native assigns. */
    bool values{false};
    std::vector<Binding> bindings;
    /** The item the cell's views show now (bound mode), or the one assigned to it (values mode). */
    Key key{kNoKey};
    /** Values mode: the item JS last rendered the cell with. */
    Key renderedKey{kNoKey};
    /** Attached to a row of the core (not free). */
    bool attached{false};
    /** Its placement props, as last applied (unset: not written since its views were made). */
    struct Placed {
      bool positioned{false};
      std::optional<bool> flex;
      std::optional<double> start;
      std::optional<double> cross;
      std::optional<double> width;
      bool rtl{false};
    } placed;
    /** Main-axis start and size of the placement last applied (a free cell left shown stays there). */
    float start{0};
    float size{0};
    bool shown{false};
    uint32_t contentVersion{0};
    /** Its cell-scoped signals (`scope: 'cell'`), `{id: value}`: cleared whenever it binds another item. */
    LoomValue signals;
  };

  // setup
  Config makeConfig(const std::vector<double>& words) const;

  // binding
  EvalContext contextFor(Key key, int64_t index, const Cell* cell = nullptr) const;
  /** Evaluates the cell's bindings for `key` and patches what changed. True when a layout-affecting value changed. */
  bool bindCell(loom::NodeTree& renderer, uint32_t slot, Key key);
  /** Rebinds a bound row in place after its fields or signals changed; its size is measured again when needed. */
  void rebindRow(loom::NodeTree& renderer, Key key);
  /** The cell for `key`: the one it has, a free one of its type (one still showing it first), or a stolen one. */
  int32_t ensureCell(loom::NodeTree& renderer, Key key, bool mustFill);
  int32_t takeFree(uint32_t type, Key key);
  int32_t stealCell(uint32_t type);
  /**
   * Frees the row's cell. Scrolled away (`linger`), the cell stays shown where it is: it is off screen and still shows
   * its item at its item's place, so hiding it would be an update now and another when it is taken again. Anything
   * else (the item deleted or retyped) hides it.
   */
  void releaseRow(loom::NodeTree& renderer, Key key, bool linger = false);
  void hideCell(loom::NodeTree& renderer, Cell& cell);
  /**
   * Hides free cells still shown that could show something wrong: every one when the places moved (`all`: a jump, a
   * shift, a splice), else the ones whose place is in the viewport (another cell shows that row now, or none should).
   */
  void hideLingering(loom::NodeTree& renderer, bool all);
  void publishCellKey(uint32_t slot, Key key);
  /** The core's measurer: bind a cell for `key`, lay it out at `width`, report its size. */
  bool measure(loom::NodeTree& renderer, Key key, float width, bool mustFill, float& size);
  void applyPlacement(loom::NodeTree& renderer, Cell& cell, const Placement& placement, bool animate = false);
  /** `itemTransition`: duration (s, 0 off), easing name, delay (s); ids for the cells' `transition`. */
  double itemDuration_{0};
  double itemDelay_{0};
  const char* itemEasing_{"ease"};
  double nextTransitionId_{0};
  void applyCross(loom::NodeTree& renderer, Cell& cell, float width);

  // frame handling
  void applyFrame(loom::NodeTree& renderer, const Frame& frame);
  void commitTree(loom::NodeTree& renderer);
  void publishHostProps(loom::NodeTree& renderer, const Frame& frame);
  void emitEvents(loom::NodeTree& renderer, const Frame& frame, double scroll);
  void requestCells(loom::NodeTree& renderer);
  void handleDrag(loom::NodeTree& renderer);
  void handleForeign(loom::NodeTree& renderer, std::chrono::steady_clock::time_point now);
  void handleRefresh(loom::NodeTree& renderer);
  Key keyOfRowTag(Tag rowTag) const;
  Tag rootTagOf(Key key) const;

  Tag tag_;
  std::shared_ptr<HostState> host_;
  ListCore core_;
  Config config_;
  bool horizontal_{false};
  /** Content length the rows of a right-to-left horizontal list are placed against. */
  double rtlContent_{0};
  bool reorderable_{false};
  uint32_t listId_{0};
  bool hold_{false};
  /** Bench-only (LoomList `loomTestHooks`): publish each bound row's placement and content version to the host. */
  bool testHooks_{false};
  bool dirty_{false};
  bool configured_{false};

  // bindings and data
  std::vector<Expr> programs_;
  std::vector<bool> programReadsNeighbour_;
  bool anyNeighbourReads_{false};
  std::unordered_map<Key, FieldRow> fields_;
  std::unordered_map<Key, LoomValue> signals_;
  /** Rows whose fields or signals changed since the last step. */
  std::unordered_set<Key> changed_;

  // cells
  std::vector<Cell> cells_;
  /** Free cells per type, most recently freed last. */
  std::unordered_map<uint32_t, std::vector<uint32_t>> free_;
  /** Row key -> the slot of its cell. */
  std::unordered_map<Key, uint32_t> rows_;
  /** Cells registered since the last layout: the renderer has not prepared their nodes yet. */
  bool unpreparedCells_{false};
  /** Per type: rows that found no cell in this step, and cells asked from JS and not yet registered. */
  std::unordered_map<uint32_t, std::vector<Key>> starved_;
  std::unordered_map<uint32_t, uint32_t> requested_;
  /** Placed rows whose cell was taken for a visible row: they bind again when a cell is free. */
  std::vector<Key> orphans_;
  /**
   * Placed rows whose values-mode cell had not rendered them yet: the core keeps them placed and sends no placement
   * again while their geometry holds, so each is placed when its cell has rendered it.
   */
  std::vector<Key> awaitingRender_;
  /** Values-mode assignments to send to JS: (slot, key). */
  std::vector<std::pair<uint32_t, Key>> assignments_;
  /** Keys whose fields JS has not sent (a row the core placed before its fields arrived). */
  std::unordered_set<Key> needFields_;
  std::unordered_set<Key> requestedFields_;
  /** Lead rows bound in this step: off-screen binds are spread over steps (the UI apply budget, plan 8.1). */
  uint32_t leadBinds_{0};
  uint32_t leadBudget_{32};
  /** A layoutRow could not run (unprepared nodes): the step commits, then runs again. */
  bool layoutRetry_{false};
  bool releasedRows_{false};
  /** A splice moved the rows since the last step: free cells left shown are hidden in it (`hideLingering`). */
  bool lingeringMoved_{false};
  /** Measuring for an animated scroll's destination: off-screen rows are measured too. */
  bool measureAll_{false};
  loom::NodeTree* renderer_{nullptr};
  uint32_t bindCount_{0};

  // host props bookkeeping
  uint32_t offsetSeq_{0};
  /** The next offset command's sequence number, recorded as the one the host must apply before its offset counts. */
  int64_t sentSeq() {
    host_->required.store(++offsetSeq_, std::memory_order_relaxed);
    return offsetSeq_;
  }
  float lastContentSize_{-1};
  OffsetMap lastMap_;
  bool mapSent_{false};
  std::vector<double> lastSticky_;
  bool released_{false};
  uint32_t lastAnchorIndex_{~0u};
  Key floatedKey_{kNoKey};
  std::chrono::steady_clock::time_point lastViewableAt_{};
  bool viewableComputed_{false};
  std::chrono::steady_clock::time_point overlayDeadline_{};
  bool overlayWaiting_{false};
  double lastScroll_{0};
  float lastViewport_{0};
 public:
  /** True when the list's laid-out size differs from the one its last step planned for. */
  bool sizeChanged(loom::NodeTree& renderer) const;

 private:
  float lastCross_{0};
  /** `onItemsShown`: keys that entered the viewport since the scroll last settled. */
  std::vector<Key> shownPending_;

  // pending commands
  struct PendingOffset {
    bool set{false};
    double offset{0};
    bool animated{false};
  } pendingOffset_;
  /**
   * The core moved the offset while the list's rows are held (before `released_`): its offset (`lastScroll_`) is sent
   * with the release, so the view never moves under what it shows until then (a replayed list's cells).
   */
  bool offsetHeld_{false};

  /**
   * An animated scroll. A close target is one host animation to its exact offset. A far target first jumps
   * to one viewport before it, then the host animates the last viewport once those rows are measured.
   */
  struct AnimatedScroll {
    bool active{false};
    bool preJumped{false};
    uint32_t index{0};
    Key key{kNoKey};
    Align align{Align::Start};
    float offset{0};
    bool hasFinal{false};
    double final{0};
  } animated_;

  void beginAnimatedScroll(uint32_t index, Align align, float offset, bool hasFinal, double final);
  /** Stores the list's measured average row size for its `listId`. */
  void rememberAverage();
  /** Sends the host animation when the destination's visible rows have sizes; true when it did. */
  bool tryFinishAnimatedScroll();
};

/** All lists of one surface. Created by the commit apply state and kept for the surface's life. */
class ListManager : public std::enable_shared_from_this<ListManager> {
 public:
  /** Runs `work` on the commit thread with the surface's tree, in order with its commits. */
  using Submit = loom::CommitThreadPoster;

  /** `submit` is the surface's `NodeTree::commitThreadPoster()`; set before the first message. */
  void setSubmit(Submit submit) {
    submit_ = std::move(submit);
  }

  /** Applies one `loom.list` message, in the order JS wrote them; the lists it touched run a step in `finish`. */
  void apply(loom::NodeTree& renderer, const loom::ChannelMessage& message);
  /** The same for an op that is already decoded. */
  void applyOp(loom::NodeTree& tree, ListOp op);
  /** After the last message of a commit: one step for each list the messages touched. */
  void finish(loom::NodeTree& renderer);
  /** After a commit: steps the lists whose laid-out size changed (a parent or an `env()` value resized them). */
  void resized(loom::NodeTree& renderer);
  /** Nodes the renderer dropped: their lists are disposed. */
  void forget(const std::vector<Tag>& tags);
  /** Tests. */
  ListController* controller(Tag tag);

 private:
  static ListOp decode(const loom::ChannelMessage& message);
  ListController& controllerFor(Tag tag);
  void wake(Tag tag);
  void stepFromHost(loom::NodeTree& tree, Tag tag);

  Submit submit_;
  std::vector<Tag> touched_;
  loom::NodeTree* current_{nullptr};
  std::unordered_map<Tag, std::unique_ptr<ListController>> controllers_;
};

} // namespace facebook::react::loom_list

#endif // LOOM_RENDERER
