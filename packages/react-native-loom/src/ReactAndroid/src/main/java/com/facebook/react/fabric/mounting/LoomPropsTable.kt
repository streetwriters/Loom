/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric.mounting

import com.facebook.proguard.annotations.DoNotStrip
import com.facebook.react.BuildConfig
import com.facebook.react.bridge.JavaOnlyArray
import com.facebook.react.bridge.JavaOnlyMap
import com.facebook.react.bridge.ReadableMap

/**
 * Loom: prop names by key id, for the whole process (the C++ table is process-wide too). The fixed
 * ids are known from the start ([LoomPropKeyIds]); C++ sends every other name once, in the first
 * [LoomPropsTable] that may use it. Names are the same String objects for the life of the process,
 * so a manager's `setProperty(view, name, value)` hashes a name whose hash is already cached.
 */
internal object LoomPropNames {
  @Volatile private var names: Array<String?> = arrayOfNulls<String>(512).also { table ->
    LoomPropKeyIds.FIXED_NAMES.forEachIndexed { id, name -> table[id] = name.intern() }
  }

  fun name(id: Int): String = names[id] ?: error("Loom: prop key $id has no name")

  /** The name of `id`, or null for an id no name was registered for. */
  fun nameOrNull(id: Int): String? = names.getOrNull(id)

  fun count(): Int = names.size

  @Synchronized
  fun register(firstId: Int, newNames: Array<String?>) {
    if (newNames.isEmpty()) return
    var table = names
    val end = firstId + newNames.size
    if (end > table.size) {
      table = table.copyOf(maxOf(end, table.size * 2))
    }
    for (index in newNames.indices) {
      val id = firstId + index
      val name = newNames[index] ?: continue
      if (id < LoomPropKeyIds.FIXED_COUNT) {
        // The fixed ids are generated from the C++ list; a mismatch is a build error.
        check(table[id] == name) { "Loom: prop key $id is '$name' in C++ but '${table[id]}' here" }
      } else {
        table[id] = name.intern()
      }
    }
    names = table
  }
}

/**
 * Loom: the typed props of one batch or animation frame (`LoomPropsWire` in C++).
 *
 * A slot is `count (keyId value)*`; values are documented in LoomPropsWire.h. Readers walk a slot
 * with [begin], then [nextKey] / [nextType] and one of the value readers for each entry. Numbers are
 * read as Double, as a ReadableMap holds them; objects and arrays become JavaOnlyMap/JavaOnlyArray
 * only when a reader asks for the boxed value, and a transform becomes a [LoomTransformArray].
 *
 * UI thread only (one cursor).
 */
@DoNotStrip
internal class LoomPropsTable
@DoNotStrip
constructor(
    private val offsets: IntArray,
    private val data: IntArray,
    private val doubles: DoubleArray,
    private val strings: Array<String?>,
    firstKey: Int,
    keyNames: Array<String?>,
) {
  init {
    LoomPropNames.register(firstKey, keyNames)
  }

  private var cursor = 0

  /** Whether [slot] carries props. */
  fun has(slot: Int): Boolean = slot >= 0 && slot < offsets.size && offsets[slot] >= 0

  /**
   * The paint-only shape of [slot]: true when its keys are only `opacity` (a number or null) and a
   * `transform` of numeric translations, the case a Loom view takes without its manager. Fills
   * [out]; the reader is not moved.
   */
  fun paintOnly(slot: Int, out: LoomVisualUpdate): Boolean {
    var at = offsets[slot]
    val count = data[at++]
    out.hasOpacity = false
    out.hasTranslation = false
    for (index in 0 until count) {
      val key = data[at++]
      val type = data[at++]
      when (key) {
        LoomPropKeyIds.OPACITY ->
            when (type) {
              TYPE_NULL -> out.opacity = 1f
              TYPE_INT -> out.opacity = data[at++].toFloat()
              TYPE_DOUBLE -> out.opacity = doubles[data[at++]].toFloat()
              else -> return false
            }.also { out.hasOpacity = true }
        LoomPropKeyIds.TRANSFORM -> {
          if (type != TYPE_TRANSFORM) return false
          val ops = data[at++]
          var x = 0.0
          var y = 0.0
          for (op in 0 until ops) {
            val kind = data[at++]
            val unit = data[at++]
            val value = doubles[data[at++]]
            if (unit != LoomTransformArray.UNIT_NUMBER) return false
            when (kind) {
              LoomTransformArray.OP_TRANSLATE_X -> x += value
              LoomTransformArray.OP_TRANSLATE_Y -> y += value
              else -> return false
            }
          }
          out.hasTranslation = true
          out.translateX = x
          out.translateY = y
          out.translateOps = ops
        }
        else -> return false
      }
    }
    return true
  }

  /** Positions the reader at [slot] and returns its entry count. */
  fun begin(slot: Int): Int {
    cursor = offsets[slot]
    return data[cursor++]
  }

  fun nextKey(): Int = data[cursor++]

  fun nextType(): Int = data[cursor++]

  /** A number value of [type] (int or double), or NaN for anything else (consumed). */
  fun readNumber(type: Int): Double =
      when (type) {
        TYPE_INT -> data[cursor++].toDouble()
        TYPE_DOUBLE -> doubles[data[cursor++]]
        else -> {
          skip(type)
          Double.NaN
        }
      }

  /** A string value, or null for anything else (consumed). */
  fun readString(type: Int): String? =
      if (type == TYPE_STRING) strings[data[cursor++]]
      else {
        skip(type)
        null
      }

  /** The value as a ReadableMap holds it: Double, Boolean, String, a map, an array or null. */
  fun readBoxed(type: Int): Any? =
      when (type) {
        TYPE_NULL -> null
        TYPE_FALSE -> false
        TYPE_TRUE -> true
        TYPE_INT -> data[cursor++].toDouble()
        TYPE_DOUBLE -> doubles[data[cursor++]]
        TYPE_STRING -> strings[data[cursor++]]
        TYPE_MAP -> readMap()
        TYPE_ARRAY -> readArray()
        TYPE_TRANSFORM -> readTransform()
        else -> error("Unknown Loom props value type $type")
      }

  /** A transform value (its type was read as [TYPE_TRANSFORM]): the parsed ops, consumed. */
  fun readTransform(): LoomTransformArray {
    val count = data[cursor++]
    val ops = IntArray(count * 2)
    var valueCount = 0
    val start = cursor
    for (index in 0 until count) {
      val op = data[cursor++]
      cursor += 2
      valueCount += if (op == LoomTransformArray.OP_MATRIX) 16 else 1
    }
    cursor = start
    val values = DoubleArray(valueCount)
    var write = 0
    for (index in 0 until count) {
      val op = data[cursor++]
      val unit = data[cursor++]
      val first = data[cursor++]
      ops[index * 2] = op
      ops[index * 2 + 1] = unit
      val n = if (op == LoomTransformArray.OP_MATRIX) 16 else 1
      System.arraycopy(doubles, first, values, write, n)
      write += n
    }
    return LoomTransformArray(ops, values)
  }

  /** Consumes a value. */
  fun skip(type: Int) {
    when (type) {
      TYPE_NULL, TYPE_FALSE, TYPE_TRUE -> {}
      TYPE_INT, TYPE_DOUBLE, TYPE_STRING -> cursor++
      TYPE_MAP -> repeat(data[cursor++]) {
        cursor++
        skip(data[cursor++])
      }
      TYPE_ARRAY -> repeat(data[cursor++]) { skip(data[cursor++]) }
      TYPE_TRANSFORM -> cursor += 1 + data[cursor] * 3
      else -> error("Unknown Loom props value type $type")
    }
  }

  /** The whole slot as a map with names, for a reader that needs one (or null without props). */
  fun mapAt(slot: Int): ReadableMap? {
    if (!has(slot)) return null
    val count = begin(slot)
    val map = JavaOnlyMap()
    repeat(count) {
      val name = LoomPropNames.name(nextKey())
      val type = nextType()
      putBoxed(map, name, type)
    }
    return map
  }

  private fun putBoxed(map: JavaOnlyMap, key: String, type: Int) {
    when (type) {
      TYPE_NULL -> map.putNull(key)
      TYPE_FALSE -> map.putBoolean(key, false)
      TYPE_TRUE -> map.putBoolean(key, true)
      TYPE_INT -> map.putDouble(key, data[cursor++].toDouble())
      TYPE_DOUBLE -> map.putDouble(key, doubles[data[cursor++]])
      TYPE_STRING -> map.putString(key, strings[data[cursor++]])
      TYPE_MAP -> map.putMap(key, readMap())
      TYPE_ARRAY -> map.putArray(key, readArray())
      TYPE_TRANSFORM -> map.putArray(key, readTransform())
      else -> error("Unknown Loom props value type $type")
    }
  }

  private fun readMap(): JavaOnlyMap {
    val count = data[cursor++]
    val map = JavaOnlyMap()
    repeat(count) {
      val key = strings[data[cursor++]]!!
      putBoxed(map, key, data[cursor++])
    }
    return map
  }

  private fun readArray(): JavaOnlyArray {
    val count = data[cursor++]
    val array = JavaOnlyArray()
    repeat(count) {
      when (val type = data[cursor++]) {
        TYPE_NULL -> array.pushNull()
        TYPE_FALSE -> array.pushBoolean(false)
        TYPE_TRUE -> array.pushBoolean(true)
        TYPE_INT -> array.pushDouble(data[cursor++].toDouble())
        TYPE_DOUBLE -> array.pushDouble(doubles[data[cursor++]])
        TYPE_STRING -> array.pushString(strings[data[cursor++]])
        TYPE_MAP -> array.pushMap(readMap())
        TYPE_ARRAY -> array.pushArray(readArray())
        TYPE_TRANSFORM -> array.pushArray(readTransform())
        else -> error("Unknown Loom props value type $type")
      }
    }
    return array
  }

  /**
   * Fills [out] from props slot [slot] and returns true when every key is one [LoomTypedViewProps]
   * holds with a plain value, a no-op setter key (`collapsable`), or a key `RCTView`'s manager has no
   * setter for ([known] is indexed by key id; layout keys such as `flexDirection` are in the map but
   * ignored by the stock path too). Anything else returns false with [LoomTypedViewProps.missKey]
   * set, and the caller takes the general path.
   */
  fun typedViewProps(slot: Int, known: LoomNameFilter, out: LoomTypedViewProps): Boolean {
    out.clear()
    if (!has(slot)) return out.fail("noSlot")
    val count = begin(slot)
    repeat(count) {
      val key = nextKey()
      val type = nextType()
      val ok = when (key) {
        LoomPropKeyIds.BACKGROUND_COLOR -> number(type)?.let { out.hasBackgroundColor = true; out.backgroundColor = it.toInt() } != null
        LoomPropKeyIds.OPACITY -> number(type)?.let { out.hasOpacity = true; out.opacity = it.toFloat() } != null
        LoomPropKeyIds.TEST_ID -> string(type)?.let { out.testId = it } != null
        LoomPropKeyIds.NATIVE_ID -> string(type)?.let { out.nativeId = it } != null
        LoomPropKeyIds.POINTER_EVENTS -> string(type)?.let { out.pointerEvents = it } != null
        LoomPropKeyIds.OVERFLOW -> string(type)?.let { out.overflow = it } != null
        LoomPropKeyIds.ACCESSIBLE -> (type == TYPE_TRUE || type == TYPE_FALSE).also { if (it) { out.hasAccessible = true; out.accessible = type == TYPE_TRUE } }
        LoomPropKeyIds.FOCUSABLE -> (type == TYPE_TRUE || type == TYPE_FALSE).also { if (it) { out.hasFocusable = true; out.focusable = type == TYPE_TRUE } }
        LoomPropKeyIds.ACCESSIBILITY_STATE -> (type == TYPE_MAP).also { if (it) out.accessibilityState = readMap() }
        LoomPropKeyIds.ACCESSIBILITY_VALUE -> (type == TYPE_MAP).also { if (it) out.accessibilityValue = readMap() }
        LoomPropKeyIds.COLLAPSABLE, LoomPropKeyIds.COLLAPSABLE_CHILDREN -> skipOk(type)
        LoomPropKeyIds.ON_CLICK -> (type == TYPE_TRUE || type == TYPE_FALSE).also { if (it) { out.hasClick = true; out.click = type == TYPE_TRUE } }
        else -> {
          val border = LoomTypedViewProps.borderIndex(key)
          if (border >= 0) border(type, out, border)
          else if (LoomTypedViewProps.isNoOpKey(key)) skipOk(type)
          else !known.contains(key) && skipOk(type)
        }
      }
      if (!ok) {
        out.record(LoomPropNames.name(key))
        // A profiling build keeps scanning to name every key that stops the typed path.
        if (!BuildConfig.LOOM_PROFILE) return false
        skip(type)
      }
    }
    return out.missKey == null
  }

  private fun number(type: Int): Double? =
      when (type) {
        TYPE_INT -> data[cursor++].toDouble()
        TYPE_DOUBLE -> doubles[data[cursor++]]
        else -> null
      }

  private fun string(type: Int): String? = if (type == TYPE_STRING) strings[data[cursor++]] else null

  private fun skipOk(type: Int): Boolean {
    skip(type)
    return true
  }

  /** One value of a border width, colour or radius key; [slotIndex] says which family and entry. */
  private fun border(type: Int, out: LoomTypedViewProps, slotIndex: Int): Boolean {
    if (slotIndex < LoomTypedViewProps.COLOR_BASE) {
      val value = number(type) ?: return false
      out.borderWidths[slotIndex] = value.toFloat()
      out.borderWidthSet = out.borderWidthSet or (1 shl slotIndex)
    } else if (slotIndex < LoomTypedViewProps.RADIUS_BASE) {
      val value = number(type) ?: return false
      val index = slotIndex - LoomTypedViewProps.COLOR_BASE
      out.borderColors[index] = value.toInt()
      out.borderColorSet = out.borderColorSet or (1 shl index)
    } else {
      val index = slotIndex - LoomTypedViewProps.RADIUS_BASE
      val numeric = number(type)
      if (numeric != null) {
        out.borderRadii[index] = numeric
        out.borderRadiusText[index] = null
      } else {
        out.borderRadiusText[index] = string(type) ?: return false
      }
      out.borderRadiusSet = out.borderRadiusSet or (1 shl index)
    }
    return true
  }

  companion object {
    const val TYPE_NULL = 0
    const val TYPE_FALSE = 1
    const val TYPE_TRUE = 2
    const val TYPE_INT = 3
    const val TYPE_DOUBLE = 4
    const val TYPE_STRING = 5
    const val TYPE_MAP = 6
    const val TYPE_ARRAY = 7
    const val TYPE_TRANSFORM = 8
  }
}

/** Loom: an update of only opacity and a translation ([LoomPropsTable.paintOnly]). Reused. */
internal class LoomVisualUpdate {
  var hasOpacity = false
  var opacity = 1f
  var hasTranslation = false
  var translateX = 0.0
  var translateY = 0.0
  var translateOps = 0
}

/** Loom: whether a key id's name is in [names], decided once per id. */
internal class LoomNameFilter(private val names: Set<String>) {
  private val inside = LoomKeySet()
  private val outside = LoomKeySet()

  fun contains(key: Int): Boolean {
    if (inside.contains(key)) return true
    if (outside.contains(key)) return false
    val found = LoomPropNames.name(key) in names
    if (found) inside.add(key) else outside.add(key)
    return found
  }
}

/** Loom: a set of prop key ids, as a bit set. */
internal class LoomKeySet {
  private var bits = LongArray(8)

  fun add(key: Int) {
    val word = key ushr 6
    if (word >= bits.size) bits = bits.copyOf(maxOf(word + 1, bits.size * 2))
    bits[word] = bits[word] or (1L shl (key and 63))
  }

  fun contains(key: Int): Boolean {
    val word = key ushr 6
    return word < bits.size && (bits[word] and (1L shl (key and 63))) != 0L
  }
}

/**
 * Loom: the `RCTView` props the typed create path applies without building a props map. Each field
 * is the value the property cache would hand to the same setter. Reused across creates (UI thread
 * only).
 */
internal class LoomTypedViewProps {
  var hasBackgroundColor = false
  var backgroundColor = 0
  var hasOpacity = false
  var opacity = 1f
  var testId: String? = null
  var nativeId: String? = null
  var pointerEvents: String? = null
  var overflow: String? = null
  var hasAccessible = false
  var accessible = false
  var hasClick = false
  var click = false
  var hasFocusable = false
  var focusable = false
  var accessibilityState: ReadableMap? = null
  var accessibilityValue: ReadableMap? = null

  // Index = the position in the manager's @ReactPropGroup names (width, colour, radius).
  val borderWidths = FloatArray(BORDER_WIDTH_NAMES.size)
  var borderWidthSet = 0
  val borderColors = IntArray(BORDER_COLOR_NAMES.size)
  var borderColorSet = 0
  val borderRadii = DoubleArray(BORDER_RADIUS_NAMES.size)
  val borderRadiusText = arrayOfNulls<String>(BORDER_RADIUS_NAMES.size)
  var borderRadiusSet = 0

  /** Why the last scan failed (profiling builds read it); set by [record]. */
  var missKey: String? = null

  /** Profiling builds read every key that stopped the scan. */
  val missKeys = ArrayList<String>()

  fun record(key: String) {
    if (missKey == null) missKey = key
    if (BuildConfig.LOOM_PROFILE) missKeys.add(key)
  }

  fun fail(key: String): Boolean {
    record(key)
    return false
  }

  fun clear() {
    hasBackgroundColor = false
    hasOpacity = false
    testId = null
    nativeId = null
    pointerEvents = null
    overflow = null
    hasAccessible = false
    hasFocusable = false
    hasClick = false
    accessibilityState = null
    accessibilityValue = null
    borderWidthSet = 0
    borderColorSet = 0
    borderRadiusSet = 0
    missKey = null
    if (BuildConfig.LOOM_PROFILE) missKeys.clear()
  }

  /** Whether `onAfterUpdateTransaction` has anything to do for these props (tags it reads). */
  val needsAfterUpdate: Boolean
    get() = testId != null || accessibilityState != null || accessibilityValue != null

  companion object {
    /** `BaseViewManager` setters with empty bodies ("handled by JSResponder"): the value is skipped. */
    val NO_OP_KEYS = hashSetOf(
        "onMoveShouldSetResponder", "onMoveShouldSetResponderCapture", "onStartShouldSetResponder",
        "onStartShouldSetResponderCapture", "onResponderGrant", "onResponderReject", "onResponderStart",
        "onResponderEnd", "onResponderRelease", "onResponderMove", "onResponderTerminate",
        "onResponderTerminationRequest", "onShouldBlockNativeResponder", "onTouchStart", "onTouchMove",
        "onTouchEnd", "onTouchCancel")
    // Same order as the @ReactPropGroup names in ReactViewManager.
    val BORDER_WIDTH_NAMES = arrayOf("borderWidth", "borderLeftWidth", "borderRightWidth", "borderTopWidth", "borderBottomWidth", "borderStartWidth", "borderEndWidth")
    val BORDER_COLOR_NAMES = arrayOf("borderColor", "borderLeftColor", "borderRightColor", "borderTopColor", "borderBottomColor", "borderStartColor", "borderEndColor", "borderBlockColor", "borderBlockEndColor", "borderBlockStartColor")
    val BORDER_RADIUS_NAMES = arrayOf("borderRadius", "borderTopLeftRadius", "borderTopRightRadius", "borderBottomRightRadius", "borderBottomLeftRadius", "borderTopStartRadius", "borderTopEndRadius", "borderBottomStartRadius", "borderBottomEndRadius", "borderEndEndRadius", "borderEndStartRadius", "borderStartEndRadius", "borderStartStartRadius")
    const val COLOR_BASE = 16
    const val RADIUS_BASE = 32

    /** Border slot by key id (-1: not a border key), resolved from the names once per id. */
    private var borderSlots = IntArray(0)
    private var noOpKeys = LoomKeySet()
    private var resolvedUpTo = 0

    private fun resolve(key: Int) {
      if (key < resolvedUpTo) return
      val end = maxOf(key + 1, LoomPropNames.count())
      val slots = borderSlots.copyOf(end)
      for (id in resolvedUpTo until end) {
        val name = LoomPropNames.nameOrNull(id)
        slots[id] = if (name == null) -1 else borderIndexOf(name)
        if (name != null && name in NO_OP_KEYS) noOpKeys.add(id)
      }
      borderSlots = slots
      resolvedUpTo = end
    }

    private fun borderIndexOf(name: String): Int {
      var i = BORDER_WIDTH_NAMES.indexOf(name)
      if (i >= 0) return i
      i = BORDER_COLOR_NAMES.indexOf(name)
      if (i >= 0) return COLOR_BASE + i
      i = BORDER_RADIUS_NAMES.indexOf(name)
      return if (i >= 0) RADIUS_BASE + i else -1
    }

    /** The slot of a border key: widths first, then colours at [COLOR_BASE], radii at [RADIUS_BASE]. */
    fun borderIndex(key: Int): Int {
      resolve(key)
      return borderSlots[key]
    }

    fun isNoOpKey(key: Int): Boolean {
      resolve(key)
      return noOpKeys.contains(key)
    }
  }
}
