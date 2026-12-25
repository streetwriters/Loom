/* Copyright (c) Meta Platforms, Inc. and affiliates. */

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include <jsi/jsi.h>

namespace facebook::react {

/**
 * A source (core/LoomSources.h) whose value another library owns: Loom reads it, and the library's `Follower` publishes
 * it while something does.
 */
class LoomSourceLink {
 public:
  virtual ~LoomSourceLink() = default;
  /** Whether something reads the source now. Any thread. */
  virtual bool wanted() const = 0;
  /**
   * The value now. What reads the source is updated in the same frame: at the end of the animation frame that is
   * running, or at once. Any thread.
   */
  virtual void publish(double value) = 0;
  /** The follower stopped publishing: the last value is no longer the current one. */
  virtual void stopped() = 0;

  /** The library's side of one value. */
  class Follower {
   public:
    virtual ~Follower() = default;
    /**
     * Something started or stopped reading the source. Calls can come from any thread and out of order: ask `wanted()`
     * on the thread that starts and stops publishing. On a start, publish the current value first.
     */
    virtual void update() = 0;
  };

  /** Makes the follower of `value`, or null when it is not the library's. JavaScript thread. */
  using Connector = std::function<
      std::shared_ptr<Follower>(jsi::Runtime& runtime, const jsi::Value& value, std::weak_ptr<LoomSourceLink> link)>;
};

/** Registers the library that owns values, in place of the one before; null for none. */
void loomSetSourceConnector(LoomSourceLink::Connector connector);

/**
 * `nativeFabricUIManager.loomSourceLink(sourceId, value)`: links the source to `value`. The handle's `value` is the
 * current number while it is followed, else undefined; the link ends when the handle is collected and nothing reads the
 * source. Null when no library takes the value.
 */
jsi::Value loomLinkSource(jsi::Runtime& runtime, uint32_t sourceId, const jsi::Value& value);

/**
 * A native value another library reads: an expression over sources (core/LoomSources.h). The sources it reads count as
 * wanted for as long as it lives.
 */
class LoomSourceReader {
 public:
  virtual ~LoomSourceReader() = default;
  /** The value now; a `timing` or `spring` gives its target. Any thread. */
  virtual double value() const = 0;
  /**
   * Calls `changed` with each new value on the UI thread, `timing` and `spring` included, until `stop`. A source the UI
   * thread changed calls it at once, another in the next frame.
   */
  virtual void follow(std::function<void(double)> changed) = 0;
  virtual void stop() = 0;

  /** From `changed`: runs `task` once every reader has heard of the same change. */
  static void afterChanges(std::function<void()> task);
};

/** A reader of the expression in `spec` (JSON of JavaScript's `toSpec`), or null when it is not one. */
std::shared_ptr<LoomSourceReader> loomReadSource(const std::string& spec);

} // namespace facebook::react
