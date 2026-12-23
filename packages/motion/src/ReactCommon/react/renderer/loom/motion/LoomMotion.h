#pragma once

#if LOOM_RENDERER

#include <cstdint>
#include <functional>
#include <initializer_list>

namespace facebook::react::loom_motion {

/** The channels of the source `loom.motion`. */
enum Channel : uint8_t { kGravityX = 0, kGravityY, kGravityZ, kRotationX, kRotationY, kRotationZ, kShake, kChannels };

/** `sensors(true)` starts the platform's sensors and `sensors(false)` stops them, on the UI thread. */
void setSensors(std::function<void(bool on)> sensors);

/** The platform's sensors report `values` for the channels from `first` on. Any thread. */
void publish(Channel first, std::initializer_list<double> values);

/** Adds the C++ TurboModule `LoomMotion`. */
void registerModule();

} // namespace facebook::react::loom_motion

#endif // LOOM_RENDERER
