---
aside: false
---

# Adding props and style keys

A library can add a prop to React Native's own components, or a key to the style object, and say what it does. A `css` prop on every `View`, a `glow` style key, a `marginX` shorthand: none of them needs a change to Loom or to React Native. This needs `LOOM_API_VERSION >= 1`.

A prop is defined once in JavaScript, so React passes it on, and can be expanded there with no native code. When it has to react to the window, animate, or run on many views, the same prop is defined natively too. Native is the recommended place for anything past a shorthand.

## In JavaScript

```js
import {defineProp, defineStyle} from 'react-native-loom';

// <View css={{bg: 'tomato', pad: 12}} />
defineProp('css', {
  on: 'host',
  expand: css => ({backgroundColor: css.bg, padding: css.pad}),
});

// style={{size: 40}} stands for width and height
defineStyle('size', {expand: size => ({width: size, height: size})});
```

`expand` returns the props and style keys the value stands for. Loom writes them in place of the prop, sends only what changed, and resets a key the expansion stops emitting. The result is cached by the value, so an unchanged `css` object costs nothing on the next render. Return `null` for nothing.

The keys an expansion emits take part in everything a style key does: transitions, `when`, state styles and native values.

### What the options do

#### on

Where the prop exists: `'host'` (every host component, the default), `'View'`, `'Text'`, `'Image'`, `'ScrollView'`, `'TextInput'`, a host type name, or a list of them. A style key is shared by every component.

#### process

React Native's attribute `process`: the value is converted before it is sent (for example `processColor`).

#### diff

React Native's attribute `diff`: whether an object value changed.

#### expand

`(value, env) => object | null`. `env` has `colorScheme`, `fontScale` and `window`, each read when asked for. An expansion that reads `env` runs again only when React renders the view, so give it `cache: false`; a native expansion (below) follows the window by itself.

#### cache

False when `expand` reads anything but its value. The default is true.

#### takesOver

Defining a name twice throws, naming it. A definition with `takesOver: true` takes the prop over instead. The app that installed both libraries owns that choice; the later definition wins.

A JavaScript expansion sits under the props the element sets itself: `<View css={{pad: 12}} style={{padding: 4}} />` is padded by 4.

## Natively

A native definition of the same prop works on typed values, runs on the commit thread before layout, and can sit over the element's own props:

```cpp
#include <react/loom/Loom.h>

namespace loom = facebook::react::loom;

std::string error = loom::defineExtension("acme.css", [](loom::Extension& ext) {
  ext.defineProp("css")
      .affectsLayout(true)
      .expand([](const loom::PropValue& css, const loom::Environment& environment, loom::ExpandedProps& expanded) {
        if (const auto* background = css.get("bg")) {
          expanded.set(loom::Key::BackgroundColor, *background);
        }
        if (const auto* pad = css.get("pad")) {
          expanded.set(loom::Key::Padding, *pad);
        }
      });
});
```

`defineExtension` returns an empty string, or why the definition was refused. Definitions are process-wide and made before the first React instance starts, so call it from your library's startup, not from a view. Loom refuses a definition made later, a prop another extension already defines (unless this one says `takesOver()`), a prop that is one of React Native's own, and a requirement that is not defined.

### expand

Turns the value into other props and style keys. `ExpandedProps::set` takes a key id (`loom::Key::Width`, or `loom::PropKeys::idOf("glow")`) and a typed value; nothing is a string map or a `folly::dynamic`. What it emits lays out in the commit that carries the prop. Removing the prop, or an expansion that stops emitting a key, resets what it had emitted.

### precedence

`Precedence::BelowElementProps` is the default: the element's own props win, and an element that sets an emitted key itself owns it from then on. `Precedence::AboveElementProps` is for a theme or a design system that has to win: the expansion's keys replace the element's, and the element's later writes to them are set back.

### affectsLayout

True when a change to the prop changes layout. Loom then marks the node's style dirty. A prop that only emits keys needs it only when what it emits is layout.

### repaintOnly

`repaintOnly()` for a prop that only repaints (a color, an opacity, a transform): its changes take the fast paint-only commit and the animation lanes. A visual prop must not emit layout keys.

### needsNativeView

`needsNativeView(false)` for a prop that decorates a view without needing a native view of its own: a view whose only special props are such props can still be flattened away. A prop with `onAdded`, `onChanged` or `onRemoved` keeps its node's view unless it says so: the hooks act through the view.

### onAdded, onChanged and onRemoved

Run on the commit thread when the prop is first set, when it changes (with the previous and the new value), and when it is removed (its value `null`, or its node deleted). They get the surface and tag of the node, and must not touch views.

### on

`on({"View", "Paragraph"})` restricts the prop to the components Loom's nodes carry those names for. The default is every host component.

## Channels, the node tree and hooks

An extension that does more than expand a prop talks to its own JavaScript through a channel, and works on the node tree of a surface on the commit thread.

```cpp
loom::defineExtension("acme.pager", [](loom::Extension& ext) {
  ext.messageChannel("acme.pager.scrollTo", [](loom::NodeTree& tree, const loom::ChannelMessage& message) {
    auto& state = tree.surfaceState<PagerState>("acme.pager");
    state.page = static_cast<int>(message.words.at(0));
    tree.applyChanges();
  });
  ext.callableFromJs("acme.pager.pageCount", [](const std::vector<loom::PropValue>& arguments) {
    return loom::PropValue(3.0);
  });
  ext.afterEachLayout([](loom::NodeTree& tree) { /* the layout of this commit is applied */ });
  ext.onNodesDeleted([](loom::NodeTree& tree, const std::vector<facebook::react::Tag>& deleted) {});
});
```

### messageChannel

Ordered messages from JavaScript. `defineChannel(name)` in JavaScript returns a sender; each message carries a node tag, numbers and typed values. The handler runs on the commit thread, after the commit's node operations and before its layout, in the order JavaScript sent them.

### callableFromJs

A function JavaScript calls synchronously with `callNativeFunction(name, ...arguments)`.

### emitToJs

`loom::emitToJs(name, arguments)` tells JavaScript something happened, from any thread: the handler registered with `onNativeEvent(name, handler)` runs on the JavaScript thread. `onNativeEvent` returns a function that removes the handler.

### afterEachLayout and onNodesDeleted

Run on the commit thread after each commit's layout, and when nodes are deleted.

### NodeTree

What a handler or a hook works with, valid only inside the callback: `rootTag`, `componentNameOf`, `propsOf`, `childrenOf`, `layoutSizeOf`, `measureSubtree` (lay a subtree out on its own and read its size), `updateProps`, `setText`, `removeChild`, `sendEvent`, `applyChanges` (lay out and mount everything changed), `surfaceState` (state kept for the surface's life) and `commitThreadPoster` (a way back to the commit thread from another thread).

## Types

A prop is typed by the registries `react-native-loom` exports, which the opt-in `react-native-loom/props` merges into React Native's own interfaces once:

```ts
// acme-css/types.d.ts
import 'react-native-loom/props';

declare module 'react-native-loom' {
  interface LoomHostProps {
    css?: {bg?: string; pad?: number};
  }
  interface LoomStyle {
    size?: number;
  }
}
```

An app that installs the library sees `css` on every component and `size` in every style object, with no edit to React Native's types. The registries are `LoomHostProps` (every component), `LoomViewProps`, `LoomTextProps`, `LoomImageProps`, `LoomScrollViewProps`, `LoomTextInputProps`, and `LoomStyle`, `LoomViewStyle`, `LoomTextStyle` and `LoomImageStyle` for style keys.

## Without Loom

`defineProp` and `defineStyle` need the Loom renderer; on stock React Native they throw a `TypeError`. A library that supports both guards them the way it guards native Loom code (see [Detect Loom and build](/guide/libraries/setup)).
