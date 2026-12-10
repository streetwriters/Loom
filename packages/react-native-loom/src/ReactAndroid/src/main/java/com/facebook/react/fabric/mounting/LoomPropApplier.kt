/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.fabric.mounting

import android.view.View
import com.facebook.react.R
import com.facebook.react.uimanager.DisplayMetricsHolder
import com.facebook.react.uimanager.PixelUtil
import com.facebook.react.uimanager.ReactStylesDiffMap
import com.facebook.react.uimanager.ViewManager
import com.facebook.react.uimanager.ViewManagerPropertyUpdater
import com.facebook.react.views.view.ReactViewGroup
import com.facebook.react.views.view.ReactViewManager
import java.lang.reflect.Method
import java.util.concurrent.ConcurrentHashMap

/**
 * Loom: applies typed props ([LoomPropsTable]) to a view the way `ViewManager.updateProperties`
 * applies a props map, without building the map. One per view-manager class, built on first use.
 *
 * Every prop goes to the manager's own delegate (`setProperty(view, name, value)`, with the value a
 * ReadableMap would hold), then `onAfterUpdateTransaction` runs once, as `updateProperties` does. So
 * a library's setters, codegen delegates and overrides run exactly as before. What changes is what
 * no manager sees: there is no map, no ReactStylesDiffMap and no per-key string lookup on this side,
 * and a key the manager has no setter for is skipped without boxing its value.
 *
 * Compatibility rules (spec §9):
 * 1. A manager that overrides `updateProperties`, or reads the stored props in `updateState`, gets
 *    the map ([needsMap]); `ReactViewManager`'s own override is reproduced here.
 * 2. Typed core setters call the manager's methods, so a subclass override runs; a view is written
 *    directly only for the exact class Loom ships ([loomOwnedView]).
 * 3. Values are what a ReadableMap holds (Double, Boolean, String, maps, arrays, null).
 */
internal class LoomPropApplier private constructor(managerClass: Class<*>) {
  /** Overrides `updateProperties` or reads props in `updateState`: takes the props map. */
  val needsMap: Boolean

  /** `createView` without a props map, then [apply], does what `createView` with the map does. */
  val typedCreate: Boolean

  /** A `ReactViewManager` with the generic delegate: typed opacity and transform, and its override. */
  private val reactView: Boolean

  /** Exactly `ReactViewManager`: its views may be written directly. */
  private val loomOwnedView: Boolean

  /** The keys the generic delegate has a setter for (null: a custom delegate, which gets every key). */
  private val setterNames: Set<String>?
  private val withSetter = LoomKeySet()
  private val withoutSetter = LoomKeySet()

  init {
    var overridesUpdateProperties = false
    var readsPropsInUpdateState = false
    var overridesUpdateState = false
    var overridesCreate = false
    var overridesDelegate = false
    var cls: Class<*>? = managerClass
    while (cls != null && cls != ViewManager::class.java) {
      for (method in declaredMethods(cls)) {
        val params = method.parameterTypes
        when (method.name) {
          "updateProperties" ->
              if (params.size == 2 && params[1] == ReactStylesDiffMap::class.java &&
                  cls != ReactViewManager::class.java) {
                overridesUpdateProperties = true
              }
          "updateState" ->
              if (params.size == 3 && params[1] == ReactStylesDiffMap::class.java) {
                overridesUpdateState = true
                if (cls.name !in UPDATE_STATE_IGNORES_PROPS) readsPropsInUpdateState = true
              }
          "createViewInstance" -> if (params.size == 4) overridesCreate = true
          "createView" -> if (params.size == 5) overridesCreate = true
          "getDelegate" -> if (params.isEmpty()) overridesDelegate = true
        }
      }
      cls = cls.superclass
    }
    needsMap = overridesUpdateProperties || readsPropsInUpdateState
    typedCreate = !needsMap && !overridesCreate && !overridesUpdateState
    reactView = ReactViewManager::class.java.isAssignableFrom(managerClass) && !overridesDelegate
    loomOwnedView = managerClass == ReactViewManager::class.java
    setterNames =
        if (overridesDelegate) null
        else
            @Suppress("UNCHECKED_CAST")
            ViewManagerPropertyUpdater.getNativeProps(
                    managerClass as Class<out ViewManager<Nothing, *>>, null)
                .keys
  }

  private fun hasSetter(key: Int): Boolean {
    val names = setterNames ?: return true
    if (withSetter.contains(key)) return true
    if (withoutSetter.contains(key)) return false
    val found = LoomPropNames.name(key) in names
    if (found) withSetter.add(key) else withoutSetter.add(key)
    return found
  }

  /**
   * Applies props slot [slot] to [view], then `onAfterUpdateTransaction`. The caller checked
   * [needsMap].
   */
  fun apply(manager: ViewManager<View, *>, view: View, table: LoomPropsTable, slot: Int) {
    if (loomOwnedView && table.paintOnly(slot, paint) && applyPaint(view as ReactViewGroup, paint)) {
      return
    }
    val delegate = manager.loomDelegate()
    var accessible: Boolean? = null
    var focusable: Boolean? = null
    var directTransform = false
    var opacitySet = false
    val count = table.begin(slot)
    for (index in 0 until count) {
      val key = table.nextKey()
      val type = table.nextType()
      if (!hasSetter(key)) {
        table.skip(type)
        continue
      }
      if (reactView) {
        val reactManager = manager as ReactViewManager
        val reactViewGroup = view as ReactViewGroup
        when (key) {
          LoomPropKeyIds.OPACITY -> {
            // `@ReactProp(defaultFloat = 1f)`: null (a reset) is the default.
            val value = table.readNumber(type)
            reactManager.setOpacity(reactViewGroup, if (value.isNaN()) 1f else value.toFloat())
            opacitySet = true
            continue
          }
          LoomPropKeyIds.TRANSFORM ->
              if (type == LoomPropsTable.TYPE_TRANSFORM) {
                val transform = table.readTransform()
                if (loomOwnedView && applyTranslation(reactViewGroup, transform)) {
                  directTransform = true
                } else {
                  reactManager.setTransform(reactViewGroup, transform)
                }
                continue
              }
        }
      }
      val value = table.readBoxed(type)
      if (reactView) {
        if (key == LoomPropKeyIds.ACCESSIBLE) accessible = value as? Boolean
        if (key == LoomPropKeyIds.FOCUSABLE) focusable = value as? Boolean
      }
      delegate.setProperty(view, LoomPropNames.name(key), value)
    }
    if (reactView && accessible != null && focusable != null) {
      // ReactViewManager.updateProperties: accessible then focusable, last, when both are set.
      val reactManager = manager as ReactViewManager
      reactManager.setAccessible(view as ReactViewGroup, accessible)
      reactManager.setFocusable(view, focusable)
    }
    if (directTransform && !opacitySet) {
      // ReactViewManager.setTransformProperty follows a transform with this; with no rotation it
      // sets the alpha to the opacity.
      (view as ReactViewGroup).setBackfaceVisibilityDependantOpacity()
    }
    manager.loomAfterUpdateTransaction(view)
  }

  private val paint = LoomVisualUpdate()

  /**
   * The animation case: only opacity and a numeric translation on a core view, written as
   * `ReactViewManager.setOpacity` and `BaseViewManager.setTransformProperty` leave them. Nothing
   * else is read or written, so `onAfterUpdateTransaction` (accessibility, transform invalidation,
   * layer effects, all derived from other props) would change nothing and is skipped. False,
   * changing nothing, when the view has a transform origin or a skew animation.
   */
  private fun applyPaint(view: ReactViewGroup, paint: LoomVisualUpdate): Boolean {
    if (paint.hasTranslation) {
      if (view.getTag(R.id.transform_origin) != null ||
          view.getTag(R.id.skew_animation_matrix) != null) {
        return false
      }
      val current = view.getTag(R.id.transform)
      val defaultsSet = current is LoomTransformArray && current.isTranslationOnly
      if (current is LoomTransformArray && current.isPlainTranslation) {
        current.setTranslation(paint.translateX, paint.translateY)
      } else {
        view.setTag(R.id.transform, LoomTransformArray(paint.translateX, paint.translateY))
      }
      view.setTag(R.id.invalidate_transform, false)
      view.translationX =
          PixelUtil.toPixelFromDIP(
              loomSanitizeFloat(paint.translateX.toFloat()))
      view.translationY =
          PixelUtil.toPixelFromDIP(
              loomSanitizeFloat(paint.translateY.toFloat()))
      if (!defaultsSet) {
        resetTransformDefaults(view)
      }
    }
    if (paint.hasOpacity) {
      view.setOpacityIfPossible(paint.opacity)
    } else if (paint.hasTranslation) {
      view.setBackfaceVisibilityDependantOpacity()
    }
    return true
  }

  /** No rotation, unit scale, the default camera: what a pure translation leaves. */
  private fun resetTransformDefaults(view: View) {
    view.rotation = 0f
    view.rotationX = 0f
    view.rotationY = 0f
    view.scaleX = 1f
    view.scaleY = 1f
    val density = DisplayMetricsHolder.getScreenDisplayMetrics().density
    val target =
        loomSanitizeFloat(
            density * density * DEFAULT_CAMERA_DISTANCE * CAMERA_DISTANCE_NORMALIZATION)
    if (Math.abs(view.cameraDistance - target) > Math.abs(target) * 1e-4f) {
      view.cameraDistance = target
    }
  }

  /**
   * A transform of numeric translations only, on a core view with no transform origin or skew
   * animation: exactly what `BaseViewManager.setTransformProperty` leaves for it (the translation,
   * no rotation, unit scale, the default camera distance), without the 4x4 matrix and its
   * decomposition. False, changing nothing, for anything else.
   */
  private fun applyTranslation(view: ReactViewGroup, transform: LoomTransformArray): Boolean {
    if (!transform.isTranslationOnly ||
        view.getTag(R.id.transform_origin) != null ||
        view.getTag(R.id.skew_animation_matrix) != null) {
      return false
    }
    // A translation this path wrote last time left the rotation, scale and camera at their defaults.
    val defaultsSet = view.getTag(R.id.transform) is LoomTransformArray &&
        (view.getTag(R.id.transform) as LoomTransformArray).isTranslationOnly
    // What setTransform + onAfterUpdateTransaction record, so a later update compares against the
    // value on screen.
    view.setTag(R.id.transform, transform)
    view.setTag(R.id.invalidate_transform, false)
    val (x, y) = transform.translation()
    view.translationX =
        PixelUtil.toPixelFromDIP(loomSanitizeFloat(x.toFloat()))
    view.translationY =
        PixelUtil.toPixelFromDIP(loomSanitizeFloat(y.toFloat()))
    if (defaultsSet) {
      return true
    }
    view.rotation = 0f
    view.rotationX = 0f
    view.rotationY = 0f
    view.scaleX = 1f
    view.scaleY = 1f
    // No perspective: the default inverted camera distance, normalized as BaseViewManager does. The
    // setter invalidates unconditionally, so it runs only on a real change (the getter reads back
    // through the RenderNode, hence the tolerance).
    val density = DisplayMetricsHolder.getScreenDisplayMetrics().density
    val target =
        loomSanitizeFloat(
            density * density * DEFAULT_CAMERA_DISTANCE * CAMERA_DISTANCE_NORMALIZATION)
    if (Math.abs(view.cameraDistance - target) > Math.abs(target) * 1e-4f) {
      view.cameraDistance = target
    }
    return true
  }

  companion object {
    private val appliers = ConcurrentHashMap<Class<*>, LoomPropApplier>()

    /** The applier of [manager]'s class (UI thread). */
    fun of(manager: ViewManager<*, *>): LoomPropApplier {
      val managerClass = manager.javaClass
      return appliers[managerClass]
          ?: LoomPropApplier(managerClass).let { appliers.putIfAbsent(managerClass, it) ?: it }
    }

    /**
     * Any thread: builds the applier of a manager class ahead of its first view. Its setters are found by reflection
     * (tens of milliseconds for a launch's managers on a low-end phone), which otherwise runs in the first mount.
     */
    fun prepare(managerClass: Class<*>) {
      if (!ViewManager::class.java.isAssignableFrom(managerClass) || appliers.containsKey(managerClass)) return
      val applier = LoomPropApplier(managerClass)
      appliers.putIfAbsent(managerClass, applier)
    }

    /** The manager classes this process built appliers for. */
    fun managerClassNames(): List<String> = appliers.keys.map { it.name }

    /**
     * Core managers whose `updateState` does not read the props it is handed: the stored props need
     * not be kept for them.
     */
    private val UPDATE_STATE_IGNORES_PROPS =
        setOf(
            "com.facebook.react.views.text.PreparedLayoutTextViewManager",
            "com.facebook.react.views.scroll.ReactScrollViewManager",
            "com.facebook.react.views.scroll.ReactHorizontalScrollViewManager",
            "com.facebook.react.views.textinput.ReactTextInputManager",
            "com.facebook.react.views.modal.ReactModalHostManager",
            "com.facebook.react.views.safeareaview.ReactSafeAreaViewManager")

    private const val DEFAULT_CAMERA_DISTANCE = -1f / 0.00078125f
    private val CAMERA_DISTANCE_NORMALIZATION: Float = Math.sqrt(5.0).toFloat()

    private fun declaredMethods(cls: Class<*>): Array<Method> =
        try {
          cls.declaredMethods
        } catch (e: Throwable) {
          // A class whose method signatures cannot be resolved: treat it as overriding everything.
          arrayOf(
              ViewManager::class.java.getMethod(
                  "updateProperties", View::class.java, ReactStylesDiffMap::class.java))
        }
  }
}

/**
 * BaseViewManager's float sanitizing (React Native 0.88 has no public FloatPropertySanitizer): View
 * setters throw on NaN and infinities, so NaN becomes 0 and the rest is clamped.
 */
private fun loomSanitizeFloat(value: Float): Float =
    if (value.isNaN()) 0f else value.coerceIn(-Float.MAX_VALUE, Float.MAX_VALUE)
