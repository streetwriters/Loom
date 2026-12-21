// Replays the commit buffers the JS renderer wrote for the fold fuzzer (LOOM_REPLAY_DIR, see LoomFoldTemplateFuzz-test.js)
// through the commit reader on a real JS runtime, applies the decoded ops to a tree of views and compares it, after every
// step, with the tree React produced when each node was written on its own.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include <folly/json.h>
#include <hermes/hermes.h>
#include <jsi/JSIDynamic.h>

#include <react/renderer/componentregistry/ComponentDescriptorProviderRegistry.h>
#include <react/renderer/components/root/RootComponentDescriptor.h>
#include <react/renderer/components/view/ViewComponentDescriptor.h>
#include <react/renderer/core/EventDispatcher.h>
#include <react/renderer/loom/binding/LoomBinding.h>
#include <react/renderer/loom/binding/LoomCommitReader.h>
#include <react/renderer/uimanager/UIManager.h>

#include "../LoomHeadlessHost.h"

namespace facebook::react {

// Reaches the binding's JSI entry point, which the runtime normally calls.
struct LoomBindingTestAccess {
  static void commit(LoomBinding& binding, jsi::Runtime& runtime, const jsi::Value* arguments) {
    binding.loomCommit(runtime, arguments, 6);
  }
  static std::shared_ptr<LoomRenderer> renderer(LoomBinding& binding, SurfaceId surface) {
    return binding.findRenderer(surface);
  }
};

} // namespace facebook::react

namespace facebook::react::loom_commit {
namespace {

class VectorBuffer : public jsi::MutableBuffer {
 public:
  explicit VectorBuffer(const std::vector<double>& words) : words_(words) {}
  size_t size() const override {
    return words_.size() * sizeof(double);
  }
  uint8_t* data() override {
    return reinterpret_cast<uint8_t*>(words_.data());
  }

 private:
  std::vector<double> words_;
};

/** The binding with a headless host and no UIManager delegate, as the binding tests set it up. */
struct BindingFixture {
  BindingFixture() {
    contextContainer = std::make_shared<ContextContainer>();
    host = LoomHeadlessHost::registerIn(*contextContainer);
    ComponentDescriptorProviderRegistry providerRegistry{};
    auto registry = providerRegistry.createComponentDescriptorRegistry(ComponentDescriptorParameters{
        .eventDispatcher = EventDispatcher::Shared{}, .contextContainer = contextContainer, .flavor = nullptr});
    providerRegistry.add(concreteComponentDescriptorProvider<RootComponentDescriptor>());
    providerRegistry.add(concreteComponentDescriptorProvider<ViewComponentDescriptor>());
    RuntimeExecutor runtimeExecutor = [](std::function<void(jsi::Runtime&)>&&) {};
    uiManager = std::make_shared<UIManager>(runtimeExecutor, contextContainer);
    uiManager->setComponentDescriptorRegistry(std::move(registry));
    binding = std::make_shared<LoomBinding>(uiManager);
  }
  ~BindingFixture() {
    binding.reset();
  }
  std::shared_ptr<ContextContainer> contextContainer;
  std::shared_ptr<LoomHeadlessHost> host;
  std::shared_ptr<UIManager> uiManager;
  std::shared_ptr<LoomBinding> binding;
};

/** The renderer's tree under `tag` in the form of the JS snapshot: props and style are one map in the renderer. */
folly::dynamic rendererTree(const LoomRenderer& renderer, Tag tag) {
  std::string name;
  if (!renderer.componentNameOf(tag, name)) {
    return renderer.textContent(tag);
  }
  folly::dynamic props = folly::dynamic::object;
  if (const auto* merged = renderer.propsOf(tag)) {
    props = merged->toDynamic();
  }
  folly::dynamic children = folly::dynamic::array;
  for (const auto child : renderer.childrenOf(tag)) {
    children.push_back(rendererTree(renderer, child));
  }
  return folly::dynamic::object("type", name)("props", props)("children", children);
}

/** What the renderer's tree should be: the JS snapshot with its style folded into the props, and no `hidden`. */
folly::dynamic expectedRendererTree(const folly::dynamic& snapshot) {
  if (snapshot.isString()) {
    return snapshot;
  }
  folly::dynamic props = snapshot["props"];
  for (const auto& [key, value] : snapshot["style"].items()) {
    props[key] = value;
  }
  folly::dynamic children = folly::dynamic::array;
  for (const auto& child : snapshot["children"]) {
    children.push_back(expectedRendererTree(child));
  }
  return folly::dynamic::object("type", snapshot["type"])("props", props)("children", children);
}

struct View {
  bool isText{false};
  std::string text;
  std::string type;
  folly::dynamic props = folly::dynamic::object;
  folly::dynamic style = folly::dynamic::object;
  bool hidden{false};
  View* parent{nullptr};
  std::vector<View*> children;
};

class Tree {
 public:
  void apply(const Commit& commit) {
    for (const auto& op : commit.ops) {
      switch (op.code) {
        case Opcode::Create: {
          auto& view = node(op.tag);
          view.type = *op.typeName;
          view.isText = false;
          applyProps(view, commit, op, true);
          link(op.a, op.tag);
          if (op.inlineText) {
            auto& child = node(op.tag + 2);
            child.isText = true;
            child.text = op.text;
            link(op.tag, op.tag + 2);
          }
          break;
        }
        case Opcode::CreateText: {
          auto& view = node(op.tag);
          view.isText = true;
          view.text = op.text;
          link(op.a, op.tag);
          break;
        }
        case Opcode::Update:
          applyProps(node(op.tag), commit, op, false);
          break;
        case Opcode::Text:
          node(op.tag).text = op.text;
          break;
        case Opcode::Append:
          link(op.tag, op.a);
          break;
        case Opcode::Insert:
          link(op.tag, op.a, op.b);
          break;
        case Opcode::Remove:
          detach(node(op.a));
          break;
        case Opcode::Hide:
          node(op.tag).hidden = true;
          break;
        case Opcode::Unhide:
          node(op.tag).hidden = false;
          break;
        default:
          break;
      }
    }
  }

  folly::dynamic snapshot(Tag root) {
    folly::dynamic out = folly::dynamic::array;
    auto found = nodes_.find(root);
    if (found != nodes_.end()) {
      for (auto* child : found->second->children) {
        out.push_back(convert(*child));
      }
    }
    return out;
  }

 private:
  View& node(Tag tag) {
    auto& slot = nodes_[tag];
    if (slot == nullptr) {
      slot = std::make_unique<View>();
    }
    return *slot;
  }

  void detach(View& view) {
    if (view.parent != nullptr) {
      auto& siblings = view.parent->children;
      siblings.erase(std::remove(siblings.begin(), siblings.end(), &view), siblings.end());
      view.parent = nullptr;
    }
  }

  void link(Tag parent, Tag child, Tag before = 0) {
    if (parent == 0) {
      return;
    }
    auto& p = node(parent);
    auto& c = node(child);
    detach(c);
    c.parent = &p;
    auto at = before == 0 ? p.children.end() : std::find(p.children.begin(), p.children.end(), &node(before));
    p.children.insert(at, &c);
  }

  static void put(folly::dynamic& target, const Entry& entry) {
    switch (entry.kind) {
      case Kind::StyleRef:
        for (const auto& nested : entry.style->entries) {
          put(target, nested);
        }
        return;
      case Kind::Reset:
        target.erase(*entry.name);
        return;
      case Kind::Number:
        target[*entry.name] = entry.number;
        return;
      case Kind::True:
        target[*entry.name] = true;
        return;
      case Kind::False:
        target[*entry.name] = false;
        return;
      case Kind::String:
        target[*entry.name] = *entry.text;
        return;
      case Kind::Side:
        target[*entry.name] = entry.value.toDynamic();
        return;
    }
  }

  void applyProps(View& view, const Commit& commit, const Op& op, bool creating) {
    for (uint32_t i = 0; i < op.propsCount; i++) {
      put(view.props, commit.entries[op.propsBegin + i]);
    }
    if (op.styleCount >= 0) {
      if (!op.styleDelta) {
        view.style = folly::dynamic::object;
      }
      for (int32_t i = 0; i < op.styleCount; i++) {
        put(view.style, commit.entries[op.styleBegin + i]);
      }
    }
    (void)creating;
  }

  folly::dynamic convert(const View& view) {
    if (view.isText) {
      return view.text;
    }
    folly::dynamic children = folly::dynamic::array;
    for (auto* child : view.children) {
      children.push_back(convert(*child));
    }
    return folly::dynamic::object("type", view.type)("props", view.props)("style", view.style)("hidden", view.hidden)(
        "children", children);
  }

  std::map<Tag, std::unique_ptr<View>> nodes_;
};

std::vector<double> numbers(const folly::dynamic& array) {
  std::vector<double> out;
  out.reserve(array.size());
  for (const auto& value : array) {
    out.push_back(value.asDouble());
  }
  return out;
}

TEST(LoomCommitReplay, TheReaderBuildsTheTreeReactBuilt) {
  const char* dir = std::getenv("LOOM_REPLAY_DIR");
  if (dir == nullptr) {
    GTEST_SKIP() << "LOOM_REPLAY_DIR names the directory the template fuzzer dumped";
  }
  std::vector<std::filesystem::path> files;
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    if (entry.path().extension() == ".json") {
      files.push_back(entry.path());
    }
  }
  std::sort(files.begin(), files.end());
  ASSERT_FALSE(files.empty());

  auto runtime = facebook::hermes::makeHermesRuntime();
  size_t commits = 0;
  size_t steps = 0;
  std::map<int, size_t> opsByCode;
  size_t failures = 0;
  for (const auto& file : files) {
    std::ifstream stream(file);
    std::stringstream text;
    text << stream.rdbuf();
    const auto run = folly::parseJson(text.str());
    Tables tables;
    uint64_t identity = 0;
    Tree tree;
    size_t step = 0;
    for (const auto& item : run) {
      std::string error;
      try {
        for (const auto& commit : item["commits"]) {
          const auto defs = numbers(commit["defs"]);
          const auto ops = numbers(commit["ops"]);
          const auto sideValue = jsi::valueFromDynamic(*runtime, commit["side"]);
          const auto side = sideValue.asObject(*runtime).asArray(*runtime);
          Stats stats;
          const auto decoded = readCommit(
              *runtime,
              tables,
              1,
              defs.data(),
              defs.size(),
              ops.data(),
              ops.size(),
              side,
              identity,
              &stats,
              nullptr);
          tree.apply(decoded);
          commits++;
          for (int code = 0; code < OpcodeCount; code++) {
            opsByCode[code] += stats.opsByCode[code];
          }
        }
      } catch (const std::exception& e) {
        error = e.what();
      }
      const auto rootTag = item["commits"].empty() ? 11 : static_cast<Tag>(item["commits"][0]["rootTag"].asInt());
      const auto actual = tree.snapshot(rootTag);
      if (!error.empty() || actual != item["tree"]) {
        ADD_FAILURE() << file.filename() << " step " << step << (error.empty() ? "" : " threw " + error) << "\nexpected "
                      << folly::toJson(item["tree"]) << "\nactual   " << folly::toJson(actual);
        if (++failures >= 5) {
          return;
        }
        break;
      }
      step++;
      steps++;
    }
  }
  std::cout << "replayed " << files.size() << " files, " << steps << " steps, " << commits << " commits; ops by code:";
  for (const auto& [code, count] : opsByCode) {
    std::cout << " " << code << "=" << count;
  }
  std::cout << std::endl;
}

TEST(LoomCommitReplay, TheBindingMountsTheTreeReactBuilt) {
  const char* dir = std::getenv("LOOM_REPLAY_DIR");
  if (dir == nullptr) {
    GTEST_SKIP() << "LOOM_REPLAY_DIR names the directory the template fuzzer dumped";
  }
  std::vector<std::filesystem::path> files;
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    if (entry.path().extension() == ".json") {
      files.push_back(entry.path());
    }
  }
  std::sort(files.begin(), files.end());
  const char* limitText = std::getenv("LOOM_REPLAY_LIMIT");
  const size_t limit = limitText != nullptr ? std::stoul(limitText) : files.size();
  if (files.size() > limit) {
    files.resize(limit);
  }

  auto runtime = facebook::hermes::makeHermesRuntime();
  size_t steps = 0;
  size_t commits = 0;
  size_t failures = 0;
  for (const auto& file : files) {
    std::ifstream stream(file);
    std::stringstream text;
    text << stream.rdbuf();
    const auto run = folly::parseJson(text.str());
    BindingFixture fixture;
    size_t step = 0;
    std::string error;
    for (const auto& item : run) {
      folly::dynamic actual;
      Tag rootTag = 11;
      try {
        for (const auto& commit : item["commits"]) {
          rootTag = static_cast<Tag>(commit["rootTag"].asInt());
          LoomBinding::setSurfaceConstraints(rootTag, 400, 800, 400, 800, false, 0, 0);
          const auto defs = numbers(commit["defs"]);
          const auto ops = numbers(commit["ops"]);
          const jsi::Value arguments[6] = {
              jsi::Value(static_cast<double>(rootTag)),
              jsi::Value(*runtime, jsi::ArrayBuffer(*runtime, std::make_shared<VectorBuffer>(defs))),
              jsi::Value(static_cast<double>(defs.size())),
              jsi::Value(*runtime, jsi::ArrayBuffer(*runtime, std::make_shared<VectorBuffer>(ops))),
              jsi::Value(static_cast<double>(ops.size())),
              jsi::valueFromDynamic(*runtime, commit["side"])};
          LoomBindingTestAccess::commit(*fixture.binding, *runtime, arguments);
          commits++;
        }
        LoomBinding::synchronizeWorkerForUIManager(*fixture.uiManager);
        fixture.host->drainUIQueue();
        folly::dynamic children = folly::dynamic::array;
        if (auto renderer = LoomBindingTestAccess::renderer(*fixture.binding, rootTag)) {
          for (const auto child : renderer->childrenOf(rootTag)) {
            children.push_back(rendererTree(*renderer, child));
          }
        }
        actual = children;
      } catch (const std::exception& e) {
        error = e.what();
      }
      folly::dynamic expected = folly::dynamic::array;
      for (const auto& child : item["tree"]) {
        expected.push_back(expectedRendererTree(child));
      }
      if (!error.empty() || actual != expected) {
        ADD_FAILURE() << file.filename() << " step " << step << (error.empty() ? "" : " threw " + error) << "\nexpected "
                      << folly::toJson(expected) << "\nactual   " << folly::toJson(actual);
        failures++;
        break;
      }
      step++;
      steps++;
    }
    if (failures >= 5) {
      return;
    }
  }
  std::cout << "mounted " << files.size() << " files, " << steps << " steps, " << commits << " commits through the binding" << std::endl;
}

} // namespace
} // namespace facebook::react::loom_commit
