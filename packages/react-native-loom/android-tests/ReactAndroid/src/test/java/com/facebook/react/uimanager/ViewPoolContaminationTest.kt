/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

@file:Suppress("DEPRECATION")

package com.facebook.react.uimanager

import android.view.View
import com.facebook.react.R
import com.facebook.react.bridge.BridgeReactContext
import com.facebook.react.bridge.JavaOnlyMap
import com.facebook.react.internal.featureflags.ReactNativeFeatureFlagsForTests
import com.facebook.react.touch.JSResponderHandler
import com.facebook.react.views.view.ReactViewGroup
import com.facebook.react.views.view.ReactViewManager
import com.facebook.testutils.shadows.ShadowArguments
import org.assertj.core.api.Assertions.assertThat
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config

/**
 * A view taken from the pool after another component used it must be indistinguishable from a new one: the next
 * component writes only the props it has.
 */
@Config(shadows = [ShadowArguments::class])
@RunWith(RobolectricTestRunner::class)
class ViewPoolContaminationTest {
  private lateinit var manager: ReactViewManager
  private lateinit var context: ThemedReactContext

  @Before
  fun setUp() {
    ReactNativeFeatureFlagsForTests.setUp()
    DisplayMetricsHolder.initDisplayMetricsIfNotInitialized(RuntimeEnvironment.getApplication())
    manager = ReactViewManager()
    val base = BridgeReactContext(RuntimeEnvironment.getApplication())
    context = ThemedReactContext(base, base, null, 7)
  }

  private fun toMap(props: Map<String, Any?>): JavaOnlyMap {
    val map = JavaOnlyMap()
    for ((key, value) in props) {
      when (value) {
        is Boolean -> map.putBoolean(key, value)
        is Int -> map.putInt(key, value)
        is Double -> map.putDouble(key, value)
        is String -> map.putString(key, value)
        else -> map.putNull(key)
      }
    }
    return map
  }

  private fun create(tag: Int, props: Map<String, Any?>?): ReactViewGroup =
      manager.createView(
          tag,
          context,
          props?.let { ReactStylesDiffMap(toMap(it)) },
          null,
          JSResponderHandler())

  private fun snapshot(view: View): List<Any?> =
      listOf(
          view.alpha,
          view.elevation,
          view.rotation,
          view.translationX,
          view.scaleX,
          view.isEnabled,
          view.isFocusable,
          view.isSelected,
          view.isPressed,
          view.contentDescription,
          view.importantForAccessibility,
          view.accessibilityLiveRegion,
          view.background == null,
          view.visibility,
          view.getTag(R.id.react_test_id),
          view.getTag(R.id.accessibility_role),
          view.getTag(R.id.accessibility_state),
          view.getTag(R.id.accessibility_label),
          view.getTag(R.id.role),
          view.getTag(R.id.pointer_events),
          view.getTag(R.id.view_tag_native_id))

  @Test
  fun aPooledViewLooksNewAfterAComponentWithManyPropsUsedIt() {
    val fresh = create(1, null)
    val used =
        create(
            2,
            mapOf(
                "opacity" to 0.4,
                "testID" to "first",
                "nativeID" to "first-native",
                "accessible" to true,
                "accessibilityLabel" to "first label",
                "accessibilityRole" to "button",
                "importantForAccessibility" to "no-hide-descendants",
                "backgroundColor" to 0xFFFF0000.toInt(),
                "pointerEvents" to "none"))
    manager.onDropViewInstance(used)
    val reused = create(3, null)

    assertThat(snapshot(reused)).isEqualTo(snapshot(fresh))
  }
}
