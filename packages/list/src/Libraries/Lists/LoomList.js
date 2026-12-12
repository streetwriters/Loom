/**
 * LoomList: a recycled list whose windowing, layout and binding run natively.
 *
 * Every item type has a small pool of cells. A cell is a React component instance rendered once with a real item;
 * the compiler recorded how the item reaches its views (LoomListBind.js), so native shows any other item in that cell
 * by evaluating those bindings in C++. Scrolling runs no JS. JS runs on data changes (it sends fields, it does not
 * render), on interaction (the cell renders once with the item it shows, then the event is dispatched), on signal and
 * store writes, and when the pool grows.
 *
 * @flow
 * @format
 */

'use strict';

const React = require('react');
const {Dimensions, StyleSheet, View, useWindowDimensions} = require('react-native');
const LoomListNativeComponent = require('./LoomListNativeComponent').default;
const {LoomListController, FLAG_FULL, FLAG_STICKY, FLAG_NO_DRAG, FLAG_NO_DROP, INDEX_PATH} = require('./LoomListController');
const {ItemScope, bindableOf, noteList} = require('./LoomListBind');
const {flattenSections, addChrome, isChrome, HEADER_ROW, FOOTER_ROW} = require('./LoomListSections');
const {extractKeys} = require('./LoomListDiff');
const Snapshot = require('../Renderer/loom/LoomSnapshot');

const KIND = {list: 0, grid: 1, masonry: 2};

export type LoomListProps = {
  data?: $ReadOnlyArray<any>,
  sections?: $ReadOnlyArray<any>,
  keyExtractor: (item: any, index: number) => string,
  renderItem: (info: {item: any, index: number, previous: any, next: any, section?: any}) => React.Node,
  renderSectionHeader?: ?({section: any}) => React.Node,
  renderSectionFooter?: ?({section: any}) => React.Node,
  getItemType?: ?(item: any, index: number) => string | number,
  getItemSpan?: ?(item: any, index: number) => 'full' | 1,
  isStickyItem?: ?(item: any, index: number) => boolean,
  isItemDraggable?: ?(item: any, index: number) => boolean,
  isItemDroppable?: ?(item: any, index: number) => boolean,
  stickyHeaderIndices?: ?$ReadOnlyArray<number>,
  maintainVisibleContentPosition?: ?{...},
  getItemLayout?: ?(data: any, index: number) => {...},
  stickySectionHeaders?: boolean,
  horizontal?: boolean,
  inverted?: boolean,
  estimatedItemSize?: number,
  itemGap?: number,
  numColumns?: number,
  masonry?: boolean,
  columnGap?: number,
  contentContainerStyle?: any,
  ListHeaderComponent?: any,
  ListFooterComponent?: any,
  ListEmptyComponent?: any,
  initialScrollIndex?: number,
  initialScrollKey?: string,
  initialScrollAlign?: 'start' | 'center' | 'end',
  initialScrollOffset?: number,
  alignItemsAtEnd?: boolean,
  maintainScrollAtEnd?: boolean | {threshold?: number},
  onStartReached?: ?(info: {distanceFromStart: number}) => void,
  onStartReachedThreshold?: number,
  onEndReached?: ?(info: {distanceFromEnd: number}) => void,
  onEndReachedThreshold?: number,
  onViewableItemsChanged?: ?(info: {viewableItems: Array<any>, changed: Array<any>}) => void,
  /** Batched once a scroll settles: the keys that came into view, for async work per item. */
  onItemsShown?: ?(keys: Array<string>) => void,
  reorderable?: boolean,
  reorderScope?: 'list' | 'section',
  reorderGroup?: string,
  onReorder?: ?(info: {key: string, fromIndex: number, toIndex: number, toSection?: ?string, item?: any, fromList?: ?string}) => void,
  onReorderOut?: ?(info: {key: string, item: any, fromIndex: number, toIndex: number}) => void,
  extraData?: mixed,
  listId?: string,
  style?: any,
  ...
};

export type LoomListHandle = {
  scrollToIndex: ({index: number, animated?: boolean, align?: string, offset?: number}) => void,
  scrollToKey: ({key: string, animated?: boolean, align?: string, offset?: number}) => void,
  scrollToOffset: ({offset: number, animated?: boolean}) => void,
  scrollToEnd: ({animated?: boolean}) => void,
  scrollToStart: ({animated?: boolean}) => void,
  getAnchor: () => ?{key: string, index: number, offset: number},
  settleReorder: (accepted: boolean) => void,
};

// Lists of one `reorderGroup` exchange rows: native reports a drop with the source list's instance id.
const groupIds = new Map<string, number>();
const reorderLists = new Map<number, {controller: LoomListController, propsRef: {current: LoomListProps}, flatRef: {current: any}}>();
let nextInstance = 1;

function groupIdOf(group: ?string): number {
  if (group == null) {
    return 0;
  }
  let id = groupIds.get(group);
  if (id == null) {
    id = groupIds.size + 1;
    groupIds.set(group, id);
  }
  return id;
}

function hashId(id: ?string): number {
  if (id == null) {
    return 0;
  }
  let hash = 5381;
  for (let i = 0; i < id.length; i++) {
    hash = ((hash << 5) + hash + id.charCodeAt(i)) | 0;
  }
  return Math.abs(hash) + 1;
}

/** The numbers the list core reads as its settings: the order is LoomListController.cpp `configure`. */
const ITEM_EASINGS = ['ease', 'linear', 'ease-in', 'ease-out', 'ease-in-out'];

const VIEW_TRANSITION: mixed = (React: any).ViewTransition ?? (React: any).unstable_ViewTransition;

/**
 * A row `renderItem` wrapped in `<ViewTransition>`: the row moves to its new place natively on insert, remove and
 * resize, as `[duration ms, easing, delay ms]`; `default="none"` (or no wrapper) is `[0, 0, 0]`.
 */
function rowTransitionWords(element: any): Array<number> {
  if (element == null || VIEW_TRANSITION == null || element.type !== VIEW_TRANSITION) {
    return [0, 0, 0];
  }
  const kind = element.props.update ?? element.props.default;
  return kind === 'none' ? [0, 0, 0] : [250, ITEM_EASINGS.indexOf('ease'), 0];
}

/** `viewabilityConfig` as [mode, percent]: 0 any pixel, 1 the item's share, 2 the viewport's. */
function viewabilityWords(config: ?{itemVisiblePercentThreshold?: number, viewAreaCoveragePercentThreshold?: number, ...}): Array<number> {
  if (config == null) {
    return [0, 0];
  }
  if (config.viewAreaCoveragePercentThreshold != null) {
    return [2, config.viewAreaCoveragePercentThreshold];
  }
  return config.itemVisiblePercentThreshold != null ? [1, config.itemVisiblePercentThreshold] : [0, 0];
}

// Rows are absolute, so the host has no size of its own along its scroll axis: unless the app sizes it, it asks an
// auto-sized parent for one window (a constrained parent still shrinks it).
function autoBasis(style: any, horizontal: boolean, extent: number): any {
  const flat = StyleSheet.flatten(style) || {};
  const sized = horizontal ? flat.width ?? flat.minWidth : flat.height ?? flat.minHeight;
  if (extent <= 0 || sized != null || flat.flex != null || flat.flexBasis != null) {
    return null;
  }
  return {flexBasis: extent};
}

// The scrolled content starts inside the list's own padding, as a scroll view's does: both paddings add up.
function paddingSides(style: any): any {
  const flat = StyleSheet.flatten(style) || {};
  const all = flat.padding;
  const v = flat.paddingVertical ?? all;
  const h = flat.paddingHorizontal ?? all;
  return {
    top: flat.paddingTop ?? v,
    bottom: flat.paddingBottom ?? v,
    left: flat.paddingLeft ?? h,
    right: flat.paddingRight ?? h,
    start: flat.paddingStart,
    end: flat.paddingEnd,
  };
}

function contentPadding(style: any, contentContainerStyle: any): any {
  const a = paddingSides(style);
  const b = paddingSides(contentContainerStyle);
  const sum = (x: ?number, y: ?number): ?number => (x == null && y == null ? undefined : (x ?? 0) + (y ?? 0));
  return {
    paddingTop: sum(a.top, b.top),
    paddingBottom: sum(a.bottom, b.bottom),
    paddingLeft: sum(a.left, b.left),
    paddingRight: sum(a.right, b.right),
    paddingStart: sum(a.start, b.start),
    paddingEnd: sum(a.end, b.end),
  };
}

function configWords(props: LoomListProps, hasSections: boolean, rowTransition: Array<number>, instance: number): Array<number> {
  const columns = Math.max(1, props.numColumns || 1);
  const kind = columns > 1 ? (props.masonry === true ? KIND.masonry : KIND.grid) : KIND.list;
  const padding = contentPadding(props.style, props.contentContainerStyle);
  const horizontal = props.horizontal === true;
  const p = padding.padding;
  // Start and end along x for each direction: the core takes the one of the list's resolved direction.
  const padLeft = padding.paddingStart ?? padding.paddingLeft ?? padding.paddingHorizontal ?? p;
  const padRight = padding.paddingEnd ?? padding.paddingRight ?? padding.paddingHorizontal ?? p;
  const padStartRtl = padding.paddingStart ?? padding.paddingRight ?? padding.paddingHorizontal ?? p ?? 0;
  const padStart = (horizontal ? padLeft : padding.paddingTop ?? padding.paddingVertical) ?? padding.padding ?? 0;
  const padEnd = (horizontal ? padRight : padding.paddingBottom ?? padding.paddingVertical) ?? padding.padding ?? 0;
  const padCrossStart = (horizontal ? padding.paddingTop ?? padding.paddingVertical : padLeft) ?? padding.padding ?? 0;
  const padCrossEnd = (horizontal ? padding.paddingBottom ?? padding.paddingVertical : padRight) ?? padding.padding ?? 0;
  const maintain = props.maintainScrollAtEnd;
  const maintainThreshold = maintain == null || maintain === false ? -1 : maintain === true ? 0.1 : maintain.threshold ?? 0.1;
  return [
    kind, // 0
    columns, // 1
    props.columnGap ?? 0, // 2
    props.itemGap ?? 0, // 3
    padStart, // 4
    padEnd, // 5
    padCrossStart, // 6
    padCrossEnd, // 7
    props.estimatedItemSize ?? 64, // 8
    props.alignItemsAtEnd === true ? 1 : 0, // 9
    0, // 10: reserved
    props.onStartReachedThreshold ?? 1, // 11
    props.onEndReachedThreshold ?? 1, // 12
    horizontal ? 1 : 0, // 13
    0, // 14: reserved
    props.loomLeadBinds ?? 0, // 15: off-screen rows bound per step (0: the default)
    props.reorderable === true ? 1 : 0, // 16
    props.reorderScope === 'section' ? 1 : 0, // 17
    hasSections && props.stickySectionHeaders === true ? 1 : 0, // 18
    hashId(props.listId), // 19
    maintainThreshold, // 20
    1, // 21: hold the list's content until the first frame is complete
    props.loomTestHooks === true ? 1 : 0, // 22: bench-only stale-frame check (LoomListController publishes loomRows)
    ...rowTransition, // 23-25: a `<ViewTransition>` row: duration ms (0: off), easing, delay ms
    ...viewabilityWords(props.viewabilityConfig), // 26-27: viewability mode and threshold
    groupIdOf(props.reorderGroup), // 28: rows move between lists of this group
    instance, // 29: this list's id for the other lists of its group
    padStartRtl, // 30: the x-axis start padding under right-to-left
  ];
}

/**
 * How many rows the first window holds: the first cells, rendered before native asks for any. Estimates run large
 * (rows shorter than estimated), and a visible row without a cell costs the first frame a JS round trip (~350 ms on a
 * low-end phone) against ~25 ms for a cell rendered up front: so one and a half viewports of the estimate, plus one.
 */
function initialCount(estimated: number, horizontal: boolean): number {
  const window = Dimensions.get('window');
  const extent = horizontal ? window.width : window.height;
  return Math.min(40, Math.ceil((extent * 1.5) / Math.max(1, estimated)) + 1);
}

// The provenance of a row's props: where each comes from in the item native binds (LoomListBind.js).
const ROW_ARGS = {item: ['p', 0, []], index: ['p', 0, [INDEX_PATH]], previous: ['p', 1, []], next: ['p', 2, []]};
const SECTION_ROW_ARGS = {
  item: ['p', 0, ['item']],
  index: ['p', 0, ['indexInSection']],
  previous: ['p', 1, ['item']],
  next: ['p', 2, ['item']],
  section: ['p', 0, ['section']],
};
const SECTION_EDGE_ARGS = {section: ['p', 0, ['section']]};

/**
 * One cell. It renders the item native shows in it now when the list comes to rest (the catch-up render), and
 * otherwise only when the list's render version changes (`extraData`, a new `renderItem`).
 */
const LoomCell = React.memo(function LoomCell({
  cell,
  version,
  flip,
}: {
  cell: any,
  version: number,
  flip: any,
}): React.Node {
  const [, force] = React.useReducer(x => x + 1, 0);
  cell.force = force;
  void version;
  noteList();
  const element = cell.list.renderCell(cell);
  return (
    <View style={flip === null ? styles.cell : [styles.cell, flip]} collapsable={false} loomCell={cell}>
      <ItemScope.Provider value={cell}>{element}</ItemScope.Provider>
    </View>
  );
});

function LoomListImpl(props: LoomListProps, ref: any): React.Node {
  const controllerRef = React.useRef<?LoomListController>(null);
  if (controllerRef.current == null) {
    controllerRef.current = new LoomListController();
  }
  const controller: LoomListController = controllerRef.current;

  const instanceRef = React.useRef(0);
  if (instanceRef.current === 0 && props.reorderGroup != null) {
    instanceRef.current = nextInstance++;
  }
  const flatRef = React.useRef<any>(null);

  const hasSections = props.sections != null;
  const sectionCache = React.useRef<any>(null);
  const flat = React.useMemo(
    () => (props.sections != null ? flattenSections(props.sections, sectionCache, props) : null),
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [props.sections, props.renderSectionHeader, props.renderSectionFooter, props.stickySectionHeaders],
  );
  const baseRows: $ReadOnlyArray<any> = flat != null ? flat.rows : props.data ?? EMPTY;
  const hasHeader = props.ListHeaderComponent != null;
  const hasFooter = props.ListFooterComponent != null;
  const hasEmpty = props.ListEmptyComponent != null;
  const data = React.useMemo(() => addChrome(baseRows, hasHeader, hasFooter, hasEmpty), [baseRows, hasHeader, hasFooter, hasEmpty]);
  const baseKey = flat != null ? flat.keyExtractor : props.keyExtractor;
  const keyExtractor = hasHeader || hasFooter || hasEmpty ? (row: any, index: number) => (isChrome(row) ? '__loom_' + row.loomChrome : baseKey(row, index)) : baseKey;
  const propsRef = React.useRef<LoomListProps>(props);
  propsRef.current = props;
  flatRef.current = flat;
  React.useEffect(() => {
    const instance = instanceRef.current;
    if (instance === 0) {
      return undefined;
    }
    reorderLists.set(instance, {controller, propsRef, flatRef});
    return () => {
      reorderLists.delete(instance);
    };
  }, [controller, props.reorderGroup]);
  const viewability = React.useRef<{now: Set<string>, reported: Set<string>, timer: ?TimeoutID}>({now: new Set(), reported: new Set(), timer: null});
  const anchorRef = React.useRef<any>(null);
  const stickyKey = props.stickyHeaderIndices != null ? props.stickyHeaderIndices.join(',') : null;

  // Keys, key ids, types and flags of the data, once per data version (the cells look items up by key id).
  const rows = React.useMemo(() => {
    const keys = extractKeys(data, keyExtractor);
    const keyIds = new Array(keys.length);
    const types = new Array(keys.length);
    const flags = new Array(keys.length);
    const current = propsRef.current;
    const getType = current.getItemType;
    const getSpan = current.getItemSpan;
    const isSticky = current.isStickyItem;
    const isDraggable = current.isItemDraggable;
    const isDroppable = current.isItemDroppable;
    // FlatList's `stickyHeaderIndices` count rows as the scroll view's children: ListHeaderComponent is 0.
    const stickyIndices = current.stickyHeaderIndices != null ? new Set(current.stickyHeaderIndices) : null;
    for (let i = 0; i < keys.length; i++) {
      const row: any = data[i];
      keyIds[i] = controller.interner.intern(keys[i]);
      let typeName: mixed = '';
      let flag = 0;
      if (isChrome(row)) {
        typeName = '__loom_' + row.loomChrome;
        flag = FLAG_FULL;
      } else if (flat != null && row.loomSection !== 'item') {
        typeName = '__loom_section_' + row.loomSection;
        flag = FLAG_FULL | (row.loomSection === 'header' && props.stickySectionHeaders === true ? FLAG_STICKY : 0);
      } else {
        const item = flat != null ? row.item : row;
        const index = flat != null ? row.indexInSection : i;
        typeName = getType != null ? getType(item, index) : '';
        if (getSpan != null && getSpan(item, index) === 'full') {
          flag |= FLAG_FULL;
        }
        if (isSticky != null && isSticky(item, index) === true) {
          flag |= FLAG_STICKY;
        }
        if (isDraggable != null && isDraggable(item, index) === false) {
          flag |= FLAG_NO_DRAG;
        }
        if (isDroppable != null && isDroppable(item, index) === false) {
          flag |= FLAG_NO_DROP;
        }
      }
      if (stickyIndices != null && stickyIndices.has(i)) {
        flag |= FLAG_STICKY;
      }
      types[i] = controller.typeIdOf(typeName);
      flags[i] = flag;
    }
    return {keys, keyIds, types, flags};
    // The callbacks' identity is ignored on purpose (an inline arrow is new on every render): they are read when
    // `data` or `extraData` changes, like keyExtractor.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [data, props.extraData, stickyKey, flat, controller]);

  const onEvent = React.useCallback(
    (event: any) => {
      const current = propsRef.current;
      switch (event.type) {
        case 'anchor':
          anchorRef.current = {key: controller.interner.nameOf(event.key), index: event.index, offset: event.offset};
          break;
        case 'startReached':
          current.onStartReached?.({distanceFromStart: event.distance});
          break;
        case 'endReached':
          current.onEndReached?.({distanceFromEnd: event.distance});
          break;
        case 'shown':
          current.onItemsShown?.(event.keys);
          break;
        case 'viewable': {
          const viewable = viewability.current;
          for (const name of (event.left: Array<string>)) {
            viewable.now.delete(name);
          }
          for (const name of (event.entered: Array<string>)) {
            viewable.now.add(name);
          }
          if (current.onViewableItemsChanged == null) {
            break;
          }
          // FlatList's contract: every viewable item, and what changed since the last call. With `minimumViewTime`,
          // an item counts once it stayed viewable that long (the report waits, and compares then).
          const report = () => {
            viewable.timer = null;
            const latest = propsRef.current;
            const state = controller.state;
            const toItem = (name: string, isViewable: boolean) => {
              const index = state == null ? -1 : controller.indexOfStateKey(controller.interner.intern(name));
              return index < 0 || state == null ? null : {key: name, index, item: (state.data: any)[index], isViewable};
            };
            const changed = [];
            for (const name of viewable.now) {
              if (!viewable.reported.has(name)) {
                changed.push(toItem(name, true));
              }
            }
            for (const name of viewable.reported) {
              if (!viewable.now.has(name)) {
                changed.push(toItem(name, false));
              }
            }
            viewable.reported = new Set(viewable.now);
            const rows = changed.filter(Boolean);
            rows.sort((a: any, b: any) => a.index - b.index);
            if (rows.length > 0 && latest.onViewableItemsChanged != null) {
              const items = [...viewable.now].map(name => toItem(name, true)).filter(Boolean);
              items.sort((a: any, b: any) => a.index - b.index);
              latest.onViewableItemsChanged({viewableItems: items, changed: rows});
            }
          };
          const wait = current.viewabilityConfig?.minimumViewTime ?? 0;
          if (wait > 0) {
            if (viewable.timer != null) {
              clearTimeout(viewable.timer);
            }
            viewable.timer = setTimeout(report, wait);
          } else {
            report();
          }
          break;
        }
        case 'reorder':
          current.onReorder?.({
            key: controller.interner.nameOf(event.key),
            fromIndex: event.from,
            toIndex: event.to,
            toSection: event.section != null ? String(event.section) : null,
          });
          break;
        case 'reorderIn': {
          // A row of another list was dropped here: both lists' callbacks run together, so one render updates both.
          const source = reorderLists.get(event.source);
          const state: any = source?.controller.state;
          if (source == null || state == null) {
            break;
          }
          const index = source.controller.indexOfStateKey(event.key);
          const row = index < 0 ? undefined : state.data[index];
          const info = {
            key: source.controller.interner.nameOf(event.key),
            item: source.flatRef.current != null ? row?.item : row,
            fromIndex: index,
            toIndex: event.to,
          };
          source.propsRef.current.onReorderOut?.(info);
          current.onReorder?.({...info, fromList: source.propsRef.current.listId ?? null});
          break;
        }
        case 'refresh':
          // The host's pull-to-refresh: run the app's RefreshControl handler (the element itself is never mounted).
          current.refreshControl?.props?.onRefresh?.();
          break;
        default:
          break;
      }
    },
    [controller],
  );

  // Rows wrapped in `<ViewTransition>` are found as they render; the first one turns the native row moves on.
  const [rowTransition, setRowTransition] = React.useState<Array<number>>([0, 0, 0]);
  const rowTransitionRef = React.useRef(rowTransition);
  const unwrapRow = (element: any): React.Node => {
    if (element == null || VIEW_TRANSITION == null || element.type !== VIEW_TRANSITION) {
      return element;
    }
    const words = rowTransitionWords(element);
    if (words[0] !== rowTransitionRef.current[0]) {
      rowTransitionRef.current = words;
      queueMicrotask(() => setRowTransition(words));
    }
    return element.props.children;
  };

  const config = React.useMemo(
    () => configWords(props, hasSections, rowTransition, instanceRef.current),
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [
      props.numColumns,
      props.masonry,
      props.columnGap,
      props.itemGap,
      props.contentContainerStyle,
      props.style,
      props.horizontal,
      props.estimatedItemSize,
      props.alignItemsAtEnd,
      props.onStartReachedThreshold,
      props.onEndReachedThreshold,
      props.reorderable,
      props.reorderScope,
      props.reorderGroup,
      props.stickySectionHeaders,
      props.listId,
      props.maintainScrollAtEnd,
      props.viewabilityConfig,
      rowTransition,
      hasSections,
    ],
  );

  // What a cell renders for the row at `index`: chrome, a section's header or footer, or the app's row with the
  // provenance of its props (none for a values-mode cell, which renders with the real item each time).
  const renderRow = (cell: any, index: number): React.Node => {
    const current = propsRef.current;
    const row: any = data[index];
    if (isChrome(row)) {
      const chrome = row === HEADER_ROW ? current.ListHeaderComponent : row === FOOTER_ROW ? current.ListFooterComponent : current.ListEmptyComponent;
      return typeof chrome === 'function' ? React.createElement(chrome) : chrome;
    }
    if (current.loomForceValues === true && !cell.values) {
      cell.fail('forced by `loomForceValues` (bench)');
    }
    const bound = !cell.values;
    if (flat != null) {
      if (row.loomSection === 'header' || row.loomSection === 'footer') {
        const render = row.loomSection === 'header' ? current.renderSectionHeader : current.renderSectionFooter;
        if (render == null) {
          return null;
        }
        return render({section: row.section, loomProps: bound ? provenance(cell, render, SECTION_EDGE_ARGS) : undefined});
      }
      const neighbour = (other: any) => (other != null && other.loomSection === 'item' ? other.item : undefined);
      return unwrapRow(current.renderItem({
        item: row.item,
        index: row.indexInSection,
        previous: neighbour(data[index - 1]),
        next: neighbour(data[index + 1]),
        section: row.section,
        loomProps: bound ? provenance(cell, current.renderItem, SECTION_ROW_ARGS) : undefined,
      }));
    }
    const previous = index > 0 && !isChrome(data[index - 1]) ? data[index - 1] : undefined;
    const next = index + 1 < data.length && !isChrome(data[index + 1]) ? data[index + 1] : undefined;
    return unwrapRow(current.renderItem({
      item: row,
      index,
      previous,
      next,
      loomProps: bound ? provenance(cell, current.renderItem, ROW_ARGS) : undefined,
    }));
  };

  const state = React.useMemo(
    () => ({
      data,
      keys: rows.keys,
      keyIds: rows.keyIds,
      types: rows.types,
      flags: rows.flags,
      extraData: props.extraData,
      config,
      initialScrollIndex: props.initialScrollIndex,
      initialScrollKey: props.initialScrollKey,
      initialScrollAlign: props.initialScrollAlign,
      initialScrollOffset: props.initialScrollOffset,
      renderRow,
      onEvent,
    }),
    // renderRow reads the latest props through propsRef; its identity does not matter.
    // eslint-disable-next-line react-hooks/exhaustive-deps
    [data, rows, props.extraData, config, onEvent],
  );
  (state: any).renderRow = renderRow;
  controller.renderState = state;

  // The cells re-render for what is not item data: extraData and a new renderItem. Never for scrolling.
  const versionRef = React.useRef({version: 0, extraData: props.extraData, renderItem: props.renderItem});
  if (versionRef.current.extraData !== props.extraData || versionRef.current.renderItem !== props.renderItem) {
    versionRef.current = {version: versionRef.current.version + 1, extraData: props.extraData, renderItem: props.renderItem};
  }
  const version = versionRef.current.version;

  // The pool: the first cells now, more when native asks (`grow`).
  const [, setPool] = React.useState(0);
  React.useEffect(() => {
    controller.onPool = () => setPool(n => n + 1);
    return () => {
      controller.onPool = null;
    };
  }, [controller]);
  // A snapshot replay shows the captured rows as placeholders of the replayed host (LoomHostConfig
  // `createHydratable`): a cell's content is whatever item native bound into it, which React's render of the cell
  // cannot match. Hydration adopts the host alone, and the cells mount in the next commit, which drops the
  // placeholders (LoomShell does the same for its region).
  const [hydrating] = React.useState(Snapshot.isHydrating);
  const [revealed, setRevealed] = React.useState(false);
  React.useLayoutEffect(() => {
    if (hydrating === true && revealed === false) {
      setRevealed(true);
    }
  }, [hydrating, revealed]);
  controller.ensureInitialCells(state, initialCount(props.estimatedItemSize ?? 64, props.horizontal === true));
  // `inverted`, as FlatList: the list is flipped along its axis and each cell flipped back.
  const flipHorizontal = props.inverted === true && props.horizontal === true;
  const flipVertical = props.inverted === true && props.horizontal !== true;
  const flip = flipHorizontal ? (flipVertical ? styles.flipXY : styles.flipX) : flipVertical ? styles.flipY : null;
  const children: Array<React.Node> = [];
  for (let i = 0; i < (hydrating === true && revealed === false ? 0 : controller.cells.length); i++) {
    const cell = controller.cells[i];
    children.push(<LoomCell key={cell.slot} cell={cell} version={version} flip={flip} />);
  }

  const hostRef = React.useRef<any>(null);
  React.useImperativeHandle(
    ref,
    () => ({
      // `findNodeHandle` and `findHostInstance_DEPRECATED` resolve a ref to its host view, as for a FlatList.
      get canonical() {
        const host = hostRef.current;
        const tag = host != null ? require('../ReactNative/RendererProxy').findNodeHandle(host) : null;
        return tag != null ? {nativeTag: tag, publicInstance: host} : null;
      },
      getNativeScrollRef: () => hostRef.current,
      scrollToIndex: ({index, animated, align, offset}) => controller.scrollToIndex(index, align ?? 'start', offset ?? 0, animated === true),
      scrollToKey: ({key, animated, align, offset}) => controller.scrollToKey(key, align ?? 'start', offset ?? 0, animated === true),
      scrollToOffset: ({offset, animated}) => controller.scrollToOffset(offset, animated === true),
      scrollToEnd: opts => controller.scrollToEnd(opts?.animated === true),
      scrollToStart: opts => controller.scrollToStart(opts?.animated === true),
      getAnchor: () => anchorRef.current,
      settleReorder: accepted => controller.settleReorder(accepted),
    }),
    [controller],
  );

  if (__DEV__) {
    warnUnsupportedProps(props);
  }
  const horizontal = props.horizontal === true;
  const window = useWindowDimensions();
  const extent = horizontal ? window.width : window.height;
  const basis = React.useMemo(() => autoBasis(props.style, horizontal, extent), [props.style, horizontal, extent]);
  const refreshControl = props.refreshControl;
  const refreshProps = refreshControl != null && refreshControl.props != null ? refreshControl.props : null;
  // RN's ScrollView resolves the two named deceleration rates in JS; the hosts take a number.
  const decelerationRate =
    props.decelerationRate === 'normal' ? 0.998 : props.decelerationRate === 'fast' ? 0.99 : props.decelerationRate;
  return (
    <LoomListNativeComponent
      {...(props: any)}
      ref={hostRef}
      style={[styles.list, horizontal ? styles.horizontal : null, basis, props.style, flip]}
      horizontal={horizontal}
      decelerationRate={decelerationRate}
      loomListController={controller}
      loomListState={state}
      loomListId={hashId(props.listId)}
      // A screen reader announces the host as a list and can say how many rows it has.
      accessibilityRole={props.accessibilityRole ?? 'list'}
      loomItemCount={data.length}
      // Cells are recycled and hidden off screen already; the host's own clipping ignores its scroll and would detach them.
      removeClippedSubviews={undefined}
      // refreshControl is read in JS: the host gets its props, never the RN element.
      refreshControl={undefined}
      loomRefresh={refreshProps != null}
      loomRefreshing={refreshProps != null && refreshProps.refreshing === true}
      loomRefreshTint={refreshProps?.tintColor ?? undefined}
      loomRefreshColors={refreshProps?.colors ?? undefined}
      loomRefreshBackground={refreshProps?.progressBackgroundColor ?? undefined}
      loomRefreshOffset={refreshProps?.progressViewOffset ?? undefined}
      loomRefreshTitle={refreshProps?.title ?? undefined}
      loomRefreshTitleColor={refreshProps?.titleColor ?? undefined}
      onLoomListEvent={(event: any) => controller.handleEvent(event.nativeEvent)}>
      {children}
    </LoomListNativeComponent>
  );
}

/** The provenance a row function receives, or undefined when it is not compiled for LoomList (values mode). */
function provenance(cell: any, render: any, args: any): any {
  if (cell.rootLp === null) {
    cell.rootLp = {cell, args};
  }
  const bindable = bindableOf(render);
  if (bindable == null) {
    cell.fail('the row function is not compiled for LoomList (renderItem must be a function the Loom Babel plugin sees)');
    return undefined;
  }
  for (const name in args) {
    const verdict = bindable[name] ?? bindable['*'];
    if (typeof verdict === 'string') {
      cell.fail('the row function: ' + verdict);
      return undefined;
    }
  }
  return cell.rootLp;
}

const EMPTY: $ReadOnlyArray<any> = [];

// Props a LoomList does not have: a dev warning beats a prop that silently does nothing.
const UNSUPPORTED_PROPS = [
  'nativeRows',
  'recycleItems',
];
const warnedUnsupported = new Set<string>();

function warnUnsupportedProps(props: any): void {
  if (
    props.inverted === true &&
    (props.reorderable === true || props.isStickyItem != null || props.stickyHeaderIndices != null) &&
    !warnedUnsupported.has('inverted')
  ) {
    warnedUnsupported.add('inverted');
    console.warn('LoomList: `inverted` cannot be combined with sticky rows or `reorderable`; use `alignItemsAtEnd` instead.');
  }
  for (const key of UNSUPPORTED_PROPS) {
    if (props[key] != null && !warnedUnsupported.has(key)) {
      warnedUnsupported.add(key);
      console.warn(
        key === 'nativeRows' || key === 'recycleItems'
          ? `LoomList: \`${key}\` is gone: every item type is a pool of recycled cells, bound natively.`
          : `LoomList: \`${key}\` is not supported and is ignored.`,
      );
    }
  }
  if (props.contentContainerStyle != null && !warnedUnsupported.has('contentContainerStyle')) {
    const style = StyleSheet.flatten(props.contentContainerStyle);
    const dropped = Object.keys(style ?? {}).filter(key => !key.startsWith('padding'));
    if (dropped.length > 0) {
      warnedUnsupported.add('contentContainerStyle');
      console.warn(`LoomList: contentContainerStyle is mapped to padding only; dropped: ${dropped.join(', ')}.`);
    }
  }
}

const styles = StyleSheet.create({
  list: {flexGrow: 1, flexShrink: 1, overflow: 'hidden'},
  horizontal: {flexDirection: 'row'},
  flipY: {transform: [{scaleY: -1}]},
  flipX: {transform: [{scaleX: -1}]},
  flipXY: {transform: [{scaleX: -1}, {scaleY: -1}]},
  // Mounted hidden: native shows a cell when it places an item in it.
  cell: {position: 'absolute', left: 0, top: 0, display: 'none'},
});

const LoomList: React.AbstractComponent<LoomListProps, LoomListHandle> = React.forwardRef<LoomListProps, LoomListHandle>(LoomListImpl);
LoomList.displayName = 'LoomList';

module.exports = LoomList;
