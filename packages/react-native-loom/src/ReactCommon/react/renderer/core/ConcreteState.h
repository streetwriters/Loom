/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

#pragma once

#include <react/cxxstableapi/UmbrellaGuard.h>

#include <functional>
#include <memory>

#include <React/Debug.h>
#include <glog/logging.h>
#include <react/renderer/core/State.h>

#ifdef RN_SERIALIZABLE_STATE
#include <React/MapBuffer.h>
#include <fbjni/fbjni.h>
#endif

namespace facebook::react {

#ifdef RN_SERIALIZABLE_STATE
template <typename StateDataT>
concept StateDataWithMapBuffer = requires(StateDataT stateData) {
  { stateData.getMapBuffer() } -> std::same_as<MapBuffer>;
};

template <typename StateDataT>
concept StateDataWithJNIReference = requires(StateDataT stateData) {
  { stateData.getJNIReference() } -> std::same_as<jni::local_ref<jobject>>;
};
#endif

/**
 * Loom: where a native `updateState` goes when the state has no live shadow node family, as for the core views the Loom
 * renderer mounts (it has no shadow tree). It receives the new data, unless the update was cancelled.
 */
class LoomStateSink {
 public:
  using Sink = std::function<void(StateData::Shared)>;

  explicit LoomStateSink(Sink sink) : sink_(std::move(sink)) {}

  void loomPublish(StateData::Shared data) const
  {
    if (sink_) {
      sink_(std::move(data));
    }
  }

 protected:
  ~LoomStateSink() = default;

 private:
  Sink sink_;
};

/*
 * Concrete and only template implementation of State interface.
 * State wraps an arbitrary data type and provides an interface to initiate a
 * state update transaction. A data object does not need to be copyable but
 * needs to be moveable.
 */
template <typename DataT>
class ConcreteState : public State {
 public:
  using Shared = std::shared_ptr<const ConcreteState>;
  using Data = DataT;
  using SharedData = std::shared_ptr<const Data>;

  /*
   * Creates an updated `State` object with given previous one and `data`.
   */
  explicit ConcreteState(SharedData data, const State &previousState) : State(std::move(data), previousState) {}

  /*
   * Creates a first-of-its-family `State` object with given `family` and
   * `data`.
   */
  explicit ConcreteState(SharedData data, ShadowNodeFamily::Weak family) : State(std::move(data), std::move(family)) {}

  ~ConcreteState() override = default;

  /*
   * Returns stored data.
   */
  const Data &getData() const
  {
    return *static_cast<const Data *>(data_.get());
  }

  /*
   * Initiate a state update process with given new data and priority.
   * This is a simplified convenience version of the method that receives a
   * function for cases where a new value of data does not depend on an old
   * value.
   */
  void updateState(Data &&newData, EventQueue::UpdateMode updateMode = EventQueue::UpdateMode::Asynchronous) const
  {
    updateState(
        [data{std::move(newData)}](const Data & /*oldData*/) -> SharedData {
          return std::make_shared<const Data>(data);
        },
        updateMode);
  }

  /*
   * Initiate a state update process with a given function (that transforms an
   * old data value to a new one) and priority. The callback function can be
   * called from any thread any moment later.
   * In case of a conflict, the `callback` might be called several times until
   * it succeeded. To cancel the state update operation, the callback needs to
   * return `nullptr`.
   */
  void updateState(
      std::function<StateData::Shared(const Data &oldData)> callback,
      EventQueue::UpdateMode updateMode = EventQueue::UpdateMode::Asynchronous) const
  {
    auto family = family_.lock();

    if (!family) {
      if (const auto *sink = dynamic_cast<const LoomStateSink *>(static_cast<const State *>(this))) {
        // Loom: a core view's state reports to the renderer through its sink.
        if (auto next = callback(getData())) {
          sink->loomPublish(std::move(next));
        }
        return;
      }
#ifndef NDEBUG
      LOG(WARNING) << "Loom: updateState on a state whose shadow node family is gone and that has no Loom sink; "
                      "the update is dropped.";
#endif
      // No more nodes of this family exist anymore,
      // updating state is impossible.
      return;
    }

    auto stateUpdate = StateUpdate{family, [=](const StateData::Shared &oldData) -> StateData::Shared {
                                     react_native_assert(oldData);
                                     return callback(*static_cast<const Data *>(oldData.get()));
                                   }};

    family->dispatchRawState(std::move(stateUpdate), updateMode);
  }

#if defined(RN_SERIALIZABLE_STATE)
  folly::dynamic getDynamic() const override
  {
    return getData().getDynamic();
  }

  void updateState(folly::dynamic &&data, EventQueue::UpdateMode updateMode = EventQueue::UpdateMode::Asynchronous)
      const override
  {
    updateState(Data(getData(), std::move(data)), updateMode);
  }

  MapBuffer getMapBuffer() const override
  {
    if constexpr (StateDataWithMapBuffer<DataT>) {
      return getData().getMapBuffer();
    } else {
      return MapBufferBuilder::EMPTY();
    }
  }

  jni::local_ref<jobject> getJNIReference() const override
  {
    if constexpr (StateDataWithJNIReference<DataT>) {
      return getData().getJNIReference();
    } else {
      return nullptr;
    }
  }
#endif
};

/** Loom: a `ConcreteState` with no shadow node family that publishes its updates to `sink` (dropped when empty). */
template <typename StateT>
class LoomSinkState final : public StateT, public LoomStateSink {
 public:
  explicit LoomSinkState(typename StateT::SharedData data, Sink sink = nullptr)
      : StateT(std::move(data), ShadowNodeFamily::Weak{}), LoomStateSink(std::move(sink))
  {
  }
};

} // namespace facebook::react
