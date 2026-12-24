/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * This source code is licensed under the MIT license found in the
 * LICENSE file in the root directory of this source tree.
 */

package com.facebook.react.views.loomlist

import com.facebook.react.bridge.ReadableArray
import com.facebook.react.module.annotations.ReactModule
import com.facebook.react.uimanager.ThemedReactContext
import com.facebook.react.uimanager.annotations.ReactProp
import com.facebook.react.views.view.ReactViewGroup
import com.facebook.react.views.view.ReactViewManager

/** The view manager of `LoomListView` (LoomListNativeComponent.js): a ReactViewGroup that scrolls its rows. */
@ReactModule(name = LoomListViewManager.REACT_CLASS)
internal class LoomListViewManager : ReactViewManager() {
  init {
    LoomListNative.listenToApplyCosts()
  }

  override fun getName(): String = REACT_CLASS

  override fun createViewInstance(context: ThemedReactContext): ReactViewGroup = LoomListView(context)

  private fun list(view: ReactViewGroup): LoomListView? = view as? LoomListView

  @ReactProp(name = "horizontal") fun setHorizontal(view: ReactViewGroup, value: Boolean) {
    list(view)?.horizontal = value
  }

  @ReactProp(name = "scrollEnabled", defaultBoolean = true) fun setScrollEnabled(view: ReactViewGroup, value: Boolean) {
    list(view)?.scrollEnabled = value
  }

  @ReactProp(name = "showsIndicator", defaultBoolean = true) fun setShowsIndicator(view: ReactViewGroup, value: Boolean) {
    list(view)?.showsIndicator = value
  }

  @ReactProp(name = "bounces", defaultBoolean = true) fun setBounces(view: ReactViewGroup, value: Boolean) {
    list(view)?.bounces = value
  }

  @ReactProp(name = "snapToInterval") fun setSnapToInterval(view: ReactViewGroup, value: Float) {
    list(view)?.snapToInterval = value
  }

  @ReactProp(name = "snapToItems") fun setSnapToItems(view: ReactViewGroup, value: Boolean) {
    list(view)?.snapToItems = value
  }

  @ReactProp(name = "snapToOffsets") fun setSnapToOffsets(view: ReactViewGroup, value: ReadableArray?) {
    val values = value?.let { array -> FloatArray(array.size()) { array.getDouble(it).toFloat() } }
    list(view)?.setSnapToOffsets(values)
  }

  @ReactProp(name = "snapToAlignment") fun setSnapToAlignment(view: ReactViewGroup, value: String?) {
    list(view)?.setSnapToAlignment(value)
  }

  @ReactProp(name = "pagingEnabled") fun setPagingEnabled(view: ReactViewGroup, value: Boolean) {
    list(view)?.setPagingEnabled(value)
  }

  @ReactProp(name = "decelerationRate") fun setDecelerationRate(view: ReactViewGroup, value: Float) {
    list(view)?.setDecelerationRate(value)
  }

  @ReactProp(name = "keyboardDismissMode") fun setKeyboardDismissMode(view: ReactViewGroup, value: String?) {
    list(view)?.keyboardDismissMode = value
  }

  @ReactProp(name = "keyboardShouldPersistTaps")
  fun setKeyboardShouldPersistTaps(view: ReactViewGroup, value: String?) {
    list(view)?.keyboardShouldPersistTaps = value
  }

  @ReactProp(name = "scrollEventThrottle") fun setScrollEventThrottle(view: ReactViewGroup, value: Int) {
    list(view)?.scrollEventThrottle = value
  }

  @ReactProp(name = "reorderable") fun setReorderable(view: ReactViewGroup, value: Boolean) {
    list(view)?.reorderable = value
  }

  // Written by the list core in a mount batch (LoomListController.cpp `publishHostProps`).

  @ReactProp(name = "loomContentSize") fun setContentSize(view: ReactViewGroup, value: Float) {
    list(view)?.setContentDip(value)
  }

  @ReactProp(name = "loomMap") fun setMap(view: ReactViewGroup, value: ReadableArray?) {
    if (value != null && value.size() >= 2) list(view)?.setMap(value.getDouble(0), value.getDouble(1))
  }

  @ReactProp(name = "loomOffset") fun setOffset(view: ReactViewGroup, value: ReadableArray?) {
    if (value != null && value.size() >= 2) list(view)?.setOffsetCommand(value.getDouble(0), value.getInt(1))
  }

  @ReactProp(name = "loomShift") fun setShift(view: ReactViewGroup, value: ReadableArray?) {
    if (value != null && value.size() >= 2) list(view)?.shiftCommand(value.getDouble(0), value.getInt(1))
  }

  @ReactProp(name = "loomAnimateTo") fun setAnimateTo(view: ReactViewGroup, value: ReadableArray?) {
    if (value != null && value.size() >= 2) list(view)?.animateCommand(value.getDouble(0), value.getInt(1))
  }

  @ReactProp(name = "loomHold") fun setHold(view: ReactViewGroup, value: Boolean) {
    list(view)?.setHold(value)
  }

  @ReactProp(name = "loomItemCount") fun setItemCount(view: ReactViewGroup, value: Int) {
    list(view)?.setItemCount(value)
  }

  @ReactProp(name = "loomRefresh") fun setRefresh(view: ReactViewGroup, value: Boolean) {
    list(view)?.setRefreshEnabled(value)
  }

  @ReactProp(name = "loomRefreshing") fun setRefreshing(view: ReactViewGroup, value: Boolean) {
    list(view)?.setRefreshing(value)
  }

  @ReactProp(name = "loomRefreshTint", customType = "Color")
  fun setRefreshTint(view: ReactViewGroup, value: Int?) {
    list(view)?.setRefreshTint(value)
  }

  @ReactProp(name = "loomRefreshColors") fun setRefreshColors(view: ReactViewGroup, value: ReadableArray?) {
    list(view)?.setRefreshColors(value?.let { colors -> IntArray(colors.size()) { colors.getInt(it) } })
  }

  @ReactProp(name = "loomRefreshBackground", customType = "Color")
  fun setRefreshBackground(view: ReactViewGroup, value: Int?) {
    list(view)?.setRefreshBackground(value)
  }

  @ReactProp(name = "loomRefreshOffset") fun setRefreshOffset(view: ReactViewGroup, value: Float) {
    list(view)?.setRefreshOffset(value)
  }

  @ReactProp(name = "loomBlank") fun setBlank(view: ReactViewGroup, value: Float) {
    list(view)?.setBlankDip(value)
  }

  @ReactProp(name = "loomRows")
  fun setRows(view: ReactViewGroup, value: ReadableArray?) {
    list(view)?.setRowChecks(value)
  }

  @ReactProp(name = "loomSticky") fun setSticky(view: ReactViewGroup, value: ReadableArray?) {
    if (value == null) {
      list(view)?.setSticky(null)
      return
    }
    val values = DoubleArray(value.size()) { value.getDouble(it) }
    list(view)?.setSticky(values)
  }

  companion object {
    const val REACT_CLASS = "LoomListView"
  }
}
