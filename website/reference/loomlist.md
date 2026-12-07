---
outline: [2, 3]
---

# LoomList

```tsx
import {LoomList, type LoomListHandle} from 'react-native-loom';

<LoomList
  data={posts}
  keyExtractor={post => post.id}
  renderItem={({item}) => <PostRow post={item} />}
/>
```

A list whose scrolling runs no JavaScript: rows are recycled React cells that native binds to each item,
from bindings the `react-native-loom/babel` plugin records. It takes `View` props as well as the ones
below. Needs the Loom renderer. Guides: [Why LoomList](/guide/lists/),
[Coming from FlatList](/guide/lists/from-flatlist).

## Data

### `data`

The items. Use `sections` instead for a sectioned list.

<p class="api-meta"><code>ReadonlyArray&lt;T&gt;</code></p>

### `sections`

Sections instead of `data`. Each has its own `data`, plus any fields your header and footer read.

<p class="api-meta"><code>ReadonlyArray&lt;&#123;data: ReadonlyArray&lt;T&gt;, ...&#125;&gt;</code></p>

### `keyExtractor`

A stable key per item. Per-item state and reorder follow the key.

<p class="api-meta"><code>(item: T, index: number) =&gt; string</code> · required</p>

### `extraData`

Anything that isn't item data but changes what rows show. A change renders the cells again.

<p class="api-meta"><code>unknown</code></p>

## Rendering rows

### `renderItem`

Renders a row. `info` has `item`, `index`, `previous` and `next` (the neighbours, for separators and
grouping) and, with `sections`, `section`.

<p class="api-meta"><code>(info: LoomListRenderInfo&lt;T, S&gt;) =&gt; ReactElement | null</code> · required</p>

### `renderSectionHeader`

A header above each section.

<p class="api-meta"><code>(&#123;section&#125;) =&gt; ReactElement | null</code></p>

### `renderSectionFooter`

A footer below each section.

<p class="api-meta"><code>(&#123;section&#125;) =&gt; ReactElement | null</code></p>

### `getItemType`

Rows of one type share cells. The root element `renderItem` returns may depend only on the type. See
[Rows](/guide/lists/rows).

`getItemType`, `getItemSpan`, `isStickyItem` and `stickyHeaderIndices` are read when `data` or `extraData`
changes, so an inline function costs nothing on re-render. Change `extraData` to apply a new result without
changing the rows.

<p class="api-meta"><code>(item: T, index: number) =&gt; string | number</code> · default: one type</p>

### `ListHeaderComponent`

Rendered before the first item.

<p class="api-meta"><code>ComponentType | ReactElement</code></p>

### `ListFooterComponent`

Rendered after the last item.

<p class="api-meta"><code>ComponentType | ReactElement</code></p>

### `ListEmptyComponent`

Rendered when there are no items.

<p class="api-meta"><code>ComponentType | ReactElement</code></p>

## Layout

See [Layouts](/guide/lists/layouts).

### `horizontal`

Scrolls sideways.

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

### `inverted`

As in FlatList: the list is flipped, so the first item sits at the bottom (the end, when horizontal). Not combined with sticky rows or `reorderable`.

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

### `numColumns`

More than one column makes a grid, or a masonry layout with `masonry`.

<p class="api-meta"><code>number</code> · default <code>1</code></p>

### `masonry`

Each item goes into the shortest column, so rows of different heights pack without gaps.

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

### `getItemSpan`

In a grid or masonry layout, `'full'` makes the item span every column.

<p class="api-meta"><code>(item: T, index: number) =&gt; &#x27;full&#x27; | 1</code> · default <code>1</code></p>

### `itemGap`

Space between rows.

<p class="api-meta"><code>number</code> · default <code>0</code></p>

### `columnGap`

Space between columns.

<p class="api-meta"><code>number</code> · default <code>0</code></p>

### `estimatedItemSize`

The size used for rows not yet measured.

<p class="api-meta"><code>number</code> · default <code>64</code></p>

### `contentContainerStyle`

Only its padding is used.

<p class="api-meta">a style</p>

### `alignItemsAtEnd`

Content shorter than the list sits at its end, as in a chat.

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

### `listId`

Names the list, so its measured average row size is remembered across mounts as a better first estimate.

<p class="api-meta"><code>string</code></p>

### `getItemLayout`

Accepted for FlatList code. LoomList measures rows natively as it places them.

<p class="api-meta">accepted, not used</p>

## Sticky rows

### `isStickyItem`

Rows that stick to the top while their content scrolls under them.

<p class="api-meta"><code>(item: T, index: number) =&gt; boolean</code></p>

### `stickyHeaderIndices`

FlatList's form of `isStickyItem`: row indices, with `ListHeaderComponent` as 0 when there is one.

<p class="api-meta"><code>number[]</code></p>

### `stickySectionHeaders`

Section headers stick until the next section pushes them out.

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

## Scrolling

See [Scrolling](/guide/lists/scrolling).

### `initialScrollIndex`

The item to open at.

<p class="api-meta"><code>number</code></p>

### `initialScrollKey`

The item to open at, by key.

<p class="api-meta"><code>string</code></p>

### `initialScrollOffset`

The offset to open at.

<p class="api-meta"><code>number</code></p>

### `initialScrollAlign`

Where the initial item sits in the viewport.

<p class="api-meta"><code>&#x27;start&#x27; | &#x27;center&#x27; | &#x27;end&#x27;</code> · default <code>&#x27;start&#x27;</code></p>

### `maintainScrollAtEnd`

Stays at the end when items are added there, while the user is within `threshold` viewports of it. `true` is `{threshold: 0.1}`.

<p class="api-meta"><code>boolean | &#123;threshold?: number&#125;</code> · default <code>false</code></p>

### `maintainVisibleContentPosition`

Accepted for FlatList code. LoomList always keeps what the user sees in place when rows are added above.

<p class="api-meta">accepted</p>

### `onStartReached`

Called when the user scrolls near the start, to load older items.

<p class="api-meta"><code>(&#123;distanceFromStart&#125;) =&gt; void</code></p>

### `onStartReachedThreshold`

How near, in viewports.

<p class="api-meta"><code>number</code> · default <code>1</code></p>

### `onEndReached`

Called when the user scrolls near the end, to load more.

<p class="api-meta"><code>(&#123;distanceFromEnd&#125;) =&gt; void</code></p>

### `onEndReachedThreshold`

How near, in viewports.

<p class="api-meta"><code>number</code> · default <code>1</code></p>

### `refreshControl`

A `RefreshControl`: its `refreshing` and `onRefresh` drive the list's own pull to refresh.

<p class="api-meta"><code>ReactElement</code></p>

## Visibility

### `onViewableItemsChanged`

As in FlatList. Each entry is `{key, index, item, isViewable}`.

<p class="api-meta"><code>(&#123;viewableItems, changed&#125;) =&gt; void</code></p>

### `viewabilityConfig`

When an item counts as viewable, as in FlatList: a share of the item or of the viewport, and how long it must stay.

<p class="api-meta"><code>&#123;itemVisiblePercentThreshold?, viewAreaCoveragePercentThreshold?, minimumViewTime?&#125;</code></p>

### `onItemsShown`

The keys that came into view, batched once a scroll settles. Use it for async work per item, such as prefetching.

<p class="api-meta"><code>(keys: string[]) =&gt; void</code></p>

## Reordering

See [Drag to reorder](/guide/lists/reorder).

### `reorderable`

Long-press and drag a row to move it.

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

### `reorderScope`

`'section'` keeps a drag inside its section; with `'list'` a row can move into another section.

<p class="api-meta"><code>&#x27;list&#x27; | &#x27;section&#x27;</code> · default <code>&#x27;list&#x27;</code></p>

### `onReorder`

Reports a move when the row is dropped: the item's key, where it was and where it went, and with
sections the section it landed in. The row stays where the user put it until your data arrives with the
item in its new place. If the new data doesn't put it there, or none arrives within a second, the rows
animate back to your data's order.

<p class="api-meta"><code>(&#123;key, fromIndex, toIndex, toSection&#125;) =&gt; void</code></p>

```tsx
onReorder={({fromIndex, toIndex}) => setItems(items => move(items, fromIndex, toIndex))}
```
## Ref handle

`LoomListHandle`, from `ref`.

### `scrollToIndex`

Scrolls to an item. `align` is `'start'`, `'center'` or `'end'`.

<p class="api-meta"><code>(&#123;index, animated?, align?, offset?&#125;) =&gt; void</code></p>

### `scrollToKey`

Scrolls to an item by key.

<p class="api-meta"><code>(&#123;key, animated?, align?, offset?&#125;) =&gt; void</code></p>

### `scrollToOffset`

Scrolls to an offset.

<p class="api-meta"><code>(&#123;offset, animated?&#125;) =&gt; void</code></p>

### `scrollToEnd`

Scrolls to the end.

<p class="api-meta"><code>(&#123;animated?&#125;) =&gt; void</code></p>

### `scrollToStart`

Scrolls to the start.

<p class="api-meta"><code>(&#123;animated?&#125;) =&gt; void</code></p>

### `getAnchor`

The first visible row and how far into it the list is scrolled.

<p class="api-meta"><code>() =&gt; &#123;key, index, offset&#125; | null</code></p>

### `settleReorder`

Decides a move right away instead of waiting for data: `true` keeps it, `false` puts the row back at once.

<p class="api-meta"><code>(accepted: boolean) =&gt; void</code></p>

## Types

- **`LoomListProps<T, S>`**: the props above, plus `View` props.
- **`LoomListSection<T>`**: `{data: ReadonlyArray<T>, [key: string]: unknown}`.
- **`LoomListRenderInfo<T, S>`**: what `renderItem` receives, `{item, index, previous, next, section?}`.
- **`LoomListHandle`**: the [ref handle](#ref-handle).
