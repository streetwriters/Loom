#pragma once

#include <react/renderer/loom/props/LoomProps.h>

namespace facebook::react::loom {

/** Loom's typed props (see "Props" above). */
using Props = facebook::react::LoomProps;
/** A prop's key id: fixed for React Native's props (`Key::`), assigned once per process for others. */
using PropKey = facebook::react::LoomPropKey;
/** A prop value (16 bytes; strings, objects, arrays and transforms are shared, never copied). */
using PropValue = facebook::react::LoomValue;
/** A parsed transform: ops with units, and matrices. */
using PropTransform = facebook::react::LoomTransform;
/** Key ids by name (`idOf`, any thread, lock-free once the name is known) and names by id (`nameOf`). */
using PropKeys = facebook::react::LoomPropKeys;
/** The fixed key ids of React Native's props (`Key::Opacity`, `Key::Transform`, `Key::Width`, ...). */
namespace Key = facebook::react::LoomKey;

} // namespace facebook::react::loom
