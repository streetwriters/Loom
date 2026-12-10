// LoomList as an extension: its JS controller talks to the `loom.list` channel, native lists live per surface.

#if LOOM_RENDERER

#include <react/loom/LoomExtensions.h>

#include <glog/logging.h>

#include "LoomListController.h"

namespace facebook::react {

namespace {

namespace loom = facebook::react::loom;

constexpr const char* kState = "loom.lists";

loom_list::ListManager& managerOf(loom::NodeTree& tree) {
  auto& manager = tree.surfaceState<loom_list::ListManager>(kState);
  manager.setSubmit(tree.commitThreadPoster());
  return manager;
}

} // namespace

void loomRegisterLists() {
  const auto error = loom::defineExtension("loom.lists", [](loom::Extension& ext) {
    ext.messageChannel("loom.list", [](loom::NodeTree& tree, const loom::ChannelMessage& message) {
      managerOf(tree).apply(tree, message);
    });
    ext.afterMessages("loom.list", [](loom::NodeTree& tree) { managerOf(tree).finish(tree); });
    ext.afterEachLayout([](loom::NodeTree& tree) { managerOf(tree).resized(tree); });
    ext.onNodesDeleted([](loom::NodeTree& tree, const std::vector<Tag>& deleted) { managerOf(tree).forget(deleted); });
    ext.callableFromJs("loom.list.cellKey", [](const std::vector<loom::PropValue>& arguments) {
      if (arguments.size() < 2) {
        return loom::PropValue(0.0);
      }
      const auto key = loom_list::ListInbox::get().cellKey(
          static_cast<Tag>(arguments[0].asDouble()), static_cast<uint32_t>(arguments[1].asDouble()));
      return loom::PropValue(static_cast<double>(key));
    });
    ext.takesPropDiffs("LoomListView");
  });
  if (!error.empty()) {
    LOG(ERROR) << error;
  }
}

} // namespace facebook::react

#endif // LOOM_RENDERER
