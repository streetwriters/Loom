---
outline: [2, 3]
---

# Babel and Metro

The build-time pieces: the Babel plugin, the Metro and Jest helpers, and the opt-in prop types. Setup
steps are in [Getting started](/guide/start/getting-started).

## Babel plugin

```js
// babel.config.js
module.exports = {
  presets: ['module:@react-native/babel-preset'],
  plugins: ['react-native-loom/babel'],
};
```

`react-native-loom/babel` is Loom's one Babel plugin. Each feature is an option, and all are on by default:
`['react-native-loom/babel', {fold: false}]` turns one off. Under another renderer the output still runs.

### `reactive`

Signal and store reads need no hook. A read in a `View` or `Text` prop or text becomes a binding, with no
render; a read in a component's body renders it again. See [The compiler](/guide/state/compiler).

<p class="api-meta"><code>boolean</code> · default <code>true</code></p>

### `listBind`

Records how each component's props reach its views, so LoomList binds recycled cells natively. Outside a LoomList the added props are `undefined`.

<p class="api-meta"><code>boolean</code> · default <code>true</code></p>

### `fold`

Host JSX trees become one hoisted descriptor and one block element per render. See [Folding](/guide/rendering/folding).

<p class="api-meta"><code>boolean</code> · default <code>true</code></p>

### `paint`

Drawings and `warp` effects are built when the app is built wherever they use only fixed values; in a
drawing that also reads props or hooks, the parts that use only fixed values are built ahead of time and the
rest runs as before. See [Drawing with paint](/guide/motion/paint-more#built-when-your-app-is-built).

<p class="api-meta"><code>boolean</code> · default <code>true</code></p>

### `signals`

Development names and source locations for signals. No change in behavior.

<p class="api-meta"><code>boolean</code> · default <code>true</code></p>

## Metro

`require('react-native-loom/integration/metro')`

### `withLoom`

Maps `react-native` and `react-native/*` to the materialized tree, so Loom's JavaScript overrides are
what gets bundled, and materializes it first if needed. It also resolves the Loom JS renderer's files,
warns once in development when the Babel plugin is missing, and hosts the Loom panel in React Native
DevTools when `@rozenite/metro` is installed (`LOOM_DEVTOOLS=0` turns that off).

<p class="api-meta"><code>withLoom(config, projectRoot, options?): MetroConfig</code></p>

```js
module.exports = withLoom(mergeConfig(getDefaultConfig(__dirname), {}), __dirname);
```

`options.lazyImports` (default `true`) loads a module's imports on first use instead of with the module;
`{lazyImports: false}` turns it off.

### `loomJestModuleNameMapper`

The `moduleNameMapper` the React Native Jest preset would give, pointed at the materialized tree. Jest
replaces a preset's mapper with the project's own, so set it in `jest.config.js`.

<p class="api-meta"><code>loomJestModuleNameMapper(projectRoot): Record&lt;string, string&gt;</code></p>

### `loomJestConfig`

The two preset options a materialized tree needs, to spread next to the preset: `moduleNameMapper`, and `transformIgnorePatterns` so React Native's sources under `node_modules/.loom` are transformed.

<p class="api-meta"><code>loomJestConfig(projectRoot, config?)</code></p>

```js
module.exports = {preset: '@react-native/jest-preset', ...loomJestConfig(__dirname)};
```

## Prop types

The props and style keys Loom adds to React Native components are opt-in types, so React Native's own
types stay unchanged until you ask for them. `loom setup` asks for them by making `tsconfig.json` extend
the config `loom materialize` writes next to Loom's tree:

```json
{
  "extends": ["@react-native/typescript-config", "./node_modules/.loom/tsconfig.json"]
}
```

On Expo, or when `setup` could not edit the file, add `"./node_modules/.loom/tsconfig.json"` to `extends`
yourself (an array of paths needs TypeScript 5 or newer; on older versions use it as the only `extends`).
The file exists after the first `loom materialize`, which `setup` runs, and again after any build; if
TypeScript says it cannot read it, run `npx loom materialize`.

The generated config does two things. It adds `react-native-loom/props` to `types`, and it resolves
`react-native`'s types from Loom's tree. Without it, React Native's types stay as they are.

TypeScript does not merge `compilerOptions` across `extends`: an option your own `tsconfig.json` sets replaces
the generated one. If you set `types`, add `react-native-loom/props` to it, or Loom's props are reported as
unknown. If you set `paths`, add the `react-native` entry, or React Native's types stay the stock ones (no
signals or native values in styles):

```json
{
  "compilerOptions": {
    "types": ["react-native-loom/props"],
    "paths": {
      "react-native": ["./node_modules/.loom/react-native/types_generated/index.d.ts"]
    }
  }
}
```

The `paths` target is relative to `baseUrl` when you set one (`"../node_modules/..."` for `"baseUrl": "./src"`),
and to the `tsconfig.json` otherwise.

### `Native values, signals and Animated values in styles`

React Native's style types accept only plain numbers and strings, so `opacity: scroll.y.interpolate(...)`
or `backgroundColor: signal` is a type error on a plain `View`. Loom's tree replaces React Native's own
`_StyleSheetTypesOverrides.d.ts`, the file React Native keeps for this. With it, the keys a value can
drive accept a native value, a Loom signal or an `Animated` value: `opacity`, the border radii,
`shadowOpacity`, `shadowRadius`, `elevation`, `flex`, `flexGrow`, `flexShrink`, `gap`, the layout lengths
(`width`, `height`, their min and max, `top`, `left`, `right`, `bottom`, `margin*`, `padding*`,
`flexBasis`), `backgroundColor`, `borderColor`, `transform` (`perspective`, `rotate`, `rotateX`,
`rotateY`, `scale`, `translateX` and the others), and a Text's `color`, `fontSize`, `letterSpacing` and
`lineHeight`. `display` also accepts a signal, and `position` accepts `'sticky'`. Everything else, and a
wrong value such as `opacity: 'x'`, is still an error.

### `What they add`

- View styles and Image styles: `transition`, `when`, and the state keys such as `':pressed'`
  ([Motion](/reference/motion), [Layout and text](/reference/layout)).
- Text styles: `when`.
- `paint` on `View`, `Text`, `ScrollView` and `TextInput`, and `warp` on the same four ([Drawing with paint](/guide/motion/paint), [Warping views](/guide/motion/warp)).
- TextInput: `textCase` and `allowedCharacters` ([Layout and text](/reference/layout#text)).
