import type * as React from 'react';
import type {ScrollViewProps, ViewProps} from 'react-native';

/** What `renderItem` receives: the item, its index, and its neighbours (for separators and grouping). */
export interface LoomListRenderInfo<T, S = unknown> {
  item: T;
  index: number;
  previous: T | undefined;
  next: T | undefined;
  /** With `sections`: the section the item is in. */
  section?: S;
}

export interface LoomListSection<T> {
  data: ReadonlyArray<T>;
  [key: string]: unknown;
}

export interface LoomListProps<T, S extends LoomListSection<T> = LoomListSection<T>>
  extends ViewProps,
    Pick<
      ScrollViewProps,
      | 'onScroll'
      | 'onScrollBeginDrag'
      | 'onScrollEndDrag'
      | 'onMomentumScrollBegin'
      | 'onMomentumScrollEnd'
      | 'scrollEventThrottle'
      | 'scrollEnabled'
      | 'bounces'
      | 'overScrollMode'
      | 'nestedScrollEnabled'
      | 'keyboardDismissMode'
      | 'keyboardShouldPersistTaps'
      | 'snapToInterval'
      | 'snapToOffsets'
      | 'snapToAlignment'
      | 'decelerationRate'
      | 'pagingEnabled'
      | 'scrollsToTop'
      | 'contentInset'
      | 'contentInsetAdjustmentBehavior'
      | 'automaticallyAdjustContentInsets'
      | 'scrollIndicatorInsets'
    > {
  data?: ReadonlyArray<T>;
  /** Sections instead of `data`: each has its own `data`. */
  sections?: ReadonlyArray<S>;
  keyExtractor: (item: T, index: number) => string;
  renderItem: (info: LoomListRenderInfo<T, S>) => React.ReactElement | null;
  renderSectionHeader?: (info: {section: S}) => React.ReactElement | null;
  renderSectionFooter?: (info: {section: S}) => React.ReactElement | null;
  /** Rows of one type share cells: the root element `renderItem` returns may depend only on the type. */
  getItemType?: (item: T, index: number) => string | number;
  /** In a grid or masonry layout, `'full'` makes the item span every column. */
  getItemSpan?: (item: T, index: number) => 'full' | 1;
  isStickyItem?: (item: T, index: number) => boolean;
  /** With `reorderable`: `false` keeps the row from being lifted. Read when `data` or `extraData` changes. */
  isItemDraggable?: (item: T, index: number) => boolean;
  /** With `reorderable`: `false` keeps a lifted row from being moved onto or past this row. Read when `data` or `extraData` changes. */
  isItemDroppable?: (item: T, index: number) => boolean;
  /** FlatList's form of `isStickyItem`: row indices, with ListHeaderComponent as 0 when there is one. */
  stickyHeaderIndices?: number[];
  /** Accepted for FlatList code: LoomList always keeps what the user sees in place when rows are added above. */
  maintainVisibleContentPosition?: {minIndexForVisible: number; autoscrollToTopThreshold?: number | null} | null;
  /** Accepted for FlatList code: LoomList measures rows natively as it places them. */
  getItemLayout?: (data: ArrayLike<T> | null | undefined, index: number) => {length: number; offset: number; index: number};
  stickySectionHeaders?: boolean;
  horizontal?: boolean;
  /** As FlatList: the list is flipped, so the first item sits at the bottom (the end, horizontally). Not with sticky rows or `reorderable`. */
  inverted?: boolean;
  /** The size used for rows not yet measured. Default 64. */
  estimatedItemSize?: number;
  /** Space between rows. */
  itemGap?: number;
  /** More than one column makes a grid (or a masonry layout with `masonry`). */
  numColumns?: number;
  masonry?: boolean;
  columnGap?: number;
  /** Only its padding is used. */
  contentContainerStyle?: ViewProps['style'];
  ListHeaderComponent?: React.ComponentType | React.ReactElement | null;
  ListFooterComponent?: React.ComponentType | React.ReactElement | null;
  ListEmptyComponent?: React.ComponentType | React.ReactElement | null;
  initialScrollIndex?: number;
  initialScrollKey?: string;
  initialScrollAlign?: 'start' | 'center' | 'end';
  initialScrollOffset?: number;
  /** Content shorter than the list sits at its end (a chat). */
  alignItemsAtEnd?: boolean;
  /** Stay at the end when items are added there, while the user is within `threshold` (in viewports) of it. */
  maintainScrollAtEnd?: boolean | {threshold?: number};
  onStartReached?: (info: {distanceFromStart: number}) => void;
  onStartReachedThreshold?: number;
  onEndReached?: (info: {distanceFromEnd: number}) => void;
  onEndReachedThreshold?: number;
  onViewableItemsChanged?: (info: {
    viewableItems: Array<{key: string; index: number; item: T; isViewable: boolean}>;
    changed: Array<{key: string; index: number; item: T; isViewable: boolean}>;
  }) => void;
  /** When an item counts as viewable, as in FlatList: a share of the item or of the viewport, and how long it must stay. */
  viewabilityConfig?: {
    itemVisiblePercentThreshold?: number;
    viewAreaCoveragePercentThreshold?: number;
    minimumViewTime?: number;
  };
  /** The keys that came into view, batched once a scroll settles: for async work per item. */
  onItemsShown?: (keys: string[]) => void;
  /** Long-press and drag to reorder; `onReorder` reports the move, and `settleReorder` accepts or undoes it. */
  reorderable?: boolean;
  reorderScope?: 'list' | 'section';
  /** Lists with the same `reorderGroup` exchange rows: a row dragged from one onto another is dropped into it. */
  reorderGroup?: string;
  /**
   * A row was moved. When it came from another list of the group, `item` is the row's item, `fromIndex` its index there
   * and `fromList` that list's `listId`; the other list gets `onReorderOut` in the same update.
   */
  onReorder?: (info: {key: string; fromIndex: number; toIndex: number; toSection?: string | null; item?: T; fromList?: string | null}) => void;
  /** A row of this list was dropped onto another list of the group. */
  onReorderOut?: (info: {key: string; item: T; fromIndex: number; toIndex: number}) => void;
  /** A RefreshControl: its `refreshing` and `onRefresh` drive the list's own pull to refresh. */
  refreshControl?: React.ReactElement;
  /** Anything that is not item data but changes what rows show: a change renders the cells again. */
  extraData?: unknown;
  /** Names the list so its measured average row size is remembered across mounts (a better first estimate). */
  listId?: string;
}

export interface LoomListHandle {
  scrollToIndex(params: {index: number; animated?: boolean; align?: 'start' | 'center' | 'end'; offset?: number}): void;
  scrollToKey(params: {key: string; animated?: boolean; align?: 'start' | 'center' | 'end'; offset?: number}): void;
  scrollToOffset(params: {offset: number; animated?: boolean}): void;
  scrollToEnd(params?: {animated?: boolean}): void;
  scrollToStart(params?: {animated?: boolean}): void;
  /** The first visible row and how far into it the list is scrolled. */
  getAnchor(): {key: string; index: number; offset: number} | null;
  /** After `onReorder`: true keeps the move, false puts the row back. */
  settleReorder(accepted: boolean): void;
}

/**
 * A list whose scrolling runs no JavaScript: rows are recycled React cells that native binds to each item, from
 * bindings the react-native-loom/babel plugin records. Needs the Loom renderer.
 */
export function LoomList<T, S extends LoomListSection<T> = LoomListSection<T>>(
  props: LoomListProps<T, S> & React.RefAttributes<LoomListHandle>,
): React.ReactElement | null;


/** Makes a library component bindable in LoomList rows: which of its props native writes, and the host view that takes them. */
export function registerListAdapter(
  component: unknown,
  adapter: {props: {[prop: string]: string}; rest?: string; host: string},
): void;

/** A pure function the compiler may run natively per item, by name. */
export function registerListProcessor(name: string, fn: (value: any) => any): void;
