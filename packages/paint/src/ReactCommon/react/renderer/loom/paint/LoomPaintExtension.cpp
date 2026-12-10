// `paint` and `warp` as an extension: the props reach LoomPaint, which the platforms draw from.

#if LOOM_RENDERER

#include <react/loom/LoomExtensions.h>

#include <glog/logging.h>

#include <mutex>
#include <unordered_map>
#include <vector>

#include "../core/LoomSources.h"
#include "LoomPaint.h"

namespace facebook::react {

namespace {

namespace loom = facebook::react::loom;

/** The `paint` and `warp` of each node that has either, and the program last compiled for a plain `paint`. */
struct PaintNodes {
  struct Entry {
    SurfaceId surface{0};
    loom::PropValue paint;
    loom::PropValue warp;
    loom::PropValue compiledPaint;
    loom::PropValue compiledWarp;
    bool compiled{false};
  };
  std::mutex mutex;
  std::unordered_map<Tag, Entry> nodes;
  std::vector<Tag> dirty;
  loom::PropValue lastValue;
  std::shared_ptr<const void> lastProgram;
};

PaintNodes& nodes() {
  static PaintNodes instance;
  return instance;
}

void set(const loom::NodeRef& node, bool isPaint, const loom::PropValue& value) {
  auto& state = nodes();
  std::lock_guard lock(state.mutex);
  auto& entry = state.nodes[node.tag];
  entry.surface = node.surface;
  (isPaint ? entry.paint : entry.warp) = value;
  state.dirty.push_back(node.tag);
}

void apply(PaintNodes& state, Tag tag) {
  const auto found = state.nodes.find(tag);
  if (found == state.nodes.end()) {
    return;
  }
  auto& entry = found->second;
  const bool hasPaint = !entry.paint.isNull();
  const bool hasWarp = !entry.warp.isNull();
  if (!hasPaint && !hasWarp) {
    LoomPaint::shared().removeProgram(tag);
    state.nodes.erase(found);
    return;
  }
  if (entry.compiled && entry.compiledPaint == entry.paint && entry.compiledWarp == entry.warp) {
    return;
  }
  try {
    if (hasPaint && !hasWarp && entry.paint.isObject() && state.lastProgram != nullptr &&
        entry.paint.identical(state.lastValue)) {
      LoomPaint::shared().setProgram(tag, state.lastProgram);
    } else {
      folly::dynamic program = hasPaint
          ? entry.paint.toDynamic()
          : folly::dynamic::object("v", 1)("below", folly::dynamic::array())("above", folly::dynamic::array());
      if (hasWarp) {
        program["warp"] = entry.warp.toDynamic();
      }
      auto handle = LoomPaint::shared().compileProgram(program);
      LoomPaint::shared().setProgram(tag, handle);
      if (hasPaint && !hasWarp) {
        state.lastValue = entry.paint;
        state.lastProgram = std::move(handle);
      }
    }
    entry.compiledPaint = entry.paint;
    entry.compiledWarp = entry.warp;
    entry.compiled = true;
  } catch (const std::exception& error) {
    LOG(ERROR) << "Loom paint: " << error.what();
  }
}

} // namespace

void loomRegisterPaint() {
  const auto error = loom::defineExtension("loom.paint", [](loom::Extension& ext) {
    for (const bool isPaint : {true, false}) {
      ext.defineProp(isPaint ? "paint" : "warp")
          .onAdded([isPaint](const loom::NodeRef& node, const loom::PropValue& value) { set(node, isPaint, value); })
          .onChanged([isPaint](const loom::NodeRef& node, const loom::PropValue&, const loom::PropValue& to) {
            set(node, isPaint, to);
          })
          .onRemoved([isPaint](const loom::NodeRef& node) { set(node, isPaint, loom::PropValue()); });
    }
    ext.afterEachLayout([](loom::NodeTree& tree) {
      auto& state = nodes();
      std::lock_guard lock(state.mutex);
      if (!state.dirty.empty()) {
        auto dirty = std::move(state.dirty);
        state.dirty.clear();
        for (const auto tag : dirty) {
          apply(state, tag);
        }
      }
      for (const auto& [tag, entry] : state.nodes) {
        if (entry.surface == tree.surface()) {
          if (const auto size = tree.layoutSizeOf(tag)) {
            LoomPaint::shared().setSize(tag, size->width, size->height);
          }
        }
      }
    });
    ext.onNodesDeleted([](loom::NodeTree&, const std::vector<Tag>& deleted) {
      auto& state = nodes();
      std::lock_guard lock(state.mutex);
      for (const auto tag : deleted) {
        if (state.nodes.erase(tag) != 0) {
          LoomPaint::shared().dropTag(tag);
        }
      }
    });
    ext.callableFromJs("loom.paint.watchHits", [](const std::vector<loom::PropValue>&) {
      LoomPaint::setHitHandler([](Tag, int kind, std::vector<int> ids, double x, double y) {
        folly::dynamic list = folly::dynamic::array();
        for (const int id : ids) {
          list.push_back(id);
        }
        loom::emitToJs("loom.paint.hit", {loom::PropValue(static_cast<double>(kind)), loom::PropValue::fromDynamic(list), loom::PropValue(x), loom::PropValue(y)});
      });
      return loom::PropValue();
    });
    ext.callableFromJs("loom.paint.export", [](const std::vector<loom::PropValue>& args) {
      if (args.size() < 7) {
        throw std::invalid_argument("loom.paint.export: expected (id, program, width, height, scale, format, quality)");
      }
      const auto id = static_cast<uint32_t>(args[0].asDouble());
      const double width = args[2].asDouble();
      const double height = args[3].asDouble();
      const double scale = args[4].asDouble();
      std::vector<float> frame;
      LoomPaint::shared().evaluate(args[1].toDynamic(), width, height, 0, frame);
      const double bleedX = frame.size() > 4 ? frame[2] + frame[4] : 0;
      const double bleedY = frame.size() > 4 ? frame[1] + frame[3] : 0;
      const int pixelWidth = std::max(1, static_cast<int>(std::lround((width + bleedX) * scale)));
      const int pixelHeight = std::max(1, static_cast<int>(std::lround((height + bleedY) * scale)));
      LoomPaint::shared().exportImage(
          std::move(frame),
          pixelWidth,
          pixelHeight,
          scale,
          args[5].getString(),
          args[6].asDouble(),
          [id](bool ok, std::string result) {
            loom::emitToJs("loom.paint.exported", {loom::PropValue(static_cast<double>(id)), loom::PropValue(ok), loom::PropValue(result)});
          });
      return loom::PropValue();
    });
    LoomSources::setChangeListener([](uint64_t key) {
      if (LoomPaint::used()) {
        LoomPaint::shared().sourceChanged(key);
      }
    });
  });
  if (!error.empty()) {
    LOG(ERROR) << "Loom paint: " << error;
  }
}

} // namespace facebook::react

#endif // LOOM_RENDERER
