/**
 * The host component of a LoomList: a native scroll host (`LoomListView`) whose children are the rows. Its view config is
 * static, so it needs no UIManager round trip. The loom-only props (`loomListController`, `loomListState`) are read by the
 * host config and never reach native.
 *
 * The base View attributes and generic events come from the platform's base view config (composed in by
 * `createViewConfig`); only the list's own props and events are declared here.
 *
 * @flow strict-local
 * @format
 */

'use strict';

const NativeComponentRegistry = require('../NativeComponent/NativeComponentRegistry');
const processColor = require('../StyleSheet/processColor').default;

const LoomListNativeComponent: $FlowFixMe = NativeComponentRegistry.get('LoomListView', () => ({
  uiViewClassName: 'LoomListView',
  bubblingEventTypes: {},
  directEventTypes: {
    topLoomListEvent: {registrationName: 'onLoomListEvent'},
    topScroll: {registrationName: 'onScroll'},
    topScrollBeginDrag: {registrationName: 'onScrollBeginDrag'},
    topScrollEndDrag: {registrationName: 'onScrollEndDrag'},
    topMomentumScrollBegin: {registrationName: 'onMomentumScrollBegin'},
    topMomentumScrollEnd: {registrationName: 'onMomentumScrollEnd'},
  },
  validAttributes: {
    horizontal: true,
    scrollEnabled: true,
    showsIndicator: true,
    bounces: true,
    overScrollMode: true,
    nestedScrollEnabled: true,
    keyboardDismissMode: true,
    snapToInterval: true,
    snapToItems: true,
    snapToOffsets: true,
    snapToAlignment: true,
    decelerationRate: true,
    contentInset: true,
    scrollIndicatorInsets: true,
    automaticallyAdjustContentInsets: true,
    contentInsetAdjustmentBehavior: true,
    keyboardShouldPersistTaps: true,
    reorderable: true,
    pagingEnabled: true,
    scrollsToTop: true,
    scrollEventThrottle: true,
    contentInsetTop: true,
    contentInsetBottom: true,
    // Written by the list core, one batch with the rows (LoomListController.cpp).
    loomOffset: true,
    loomShift: true,
    loomSeq: true,
    loomContentSize: true,
    loomMap: true,
    loomSticky: true,
    loomHold: true,
    loomListId: true,
    loomItemCount: true,
    loomRefresh: true,
    loomRefreshing: true,
    loomRefreshTint: true,
    loomRefreshColors: {process: (colors: $ReadOnlyArray<mixed>) => colors.map(c => processColor(c))},
    loomRefreshBackground: {process: processColor},
    loomRefreshOffset: true,
    loomRefreshTitle: true,
    loomRefreshTitleColor: true,
    onLoomListEvent: true,
    onScroll: true,
    onScrollBeginDrag: true,
    onScrollEndDrag: true,
    onMomentumScrollBegin: true,
    onMomentumScrollEnd: true,
  },
}));

export default LoomListNativeComponent;
