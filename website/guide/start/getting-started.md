# Getting started

This page sets Loom up in an existing app, with the Loom JS renderer on. Pick your kind of app below;
it takes about five minutes.

## Install

<PlatformTabs :tabs="['Expo', 'Bare React Native']">
<template #tab0>

**1. Add the package.** Use the Loom release that matches your SDK's React Native minor (see
[versions](#loom-and-react-native-versions)):

```sh
npx expo install react-native-loom
```

**2. Add the config plugin** to `app.json`. It turns on the Loom JS renderer by default:

```json
{
  "expo": {
    "plugins": ["react-native-loom"]
  }
}
```

To run JavaScript on the main thread, pass `["react-native-loom", {"js": "main"}]`; see
[Choosing a mode](/guide/start/modes).

**3. Add the Babel plugin**, which makes Loom state work and folds view trees
([The compiler](/guide/state/compiler)):

```js
// babel.config.js
module.exports = function (api) {
  api.cache(true);
  return {
    presets: ['babel-preset-expo'],
    plugins: ['react-native-loom/babel'],
  };
};
```

**4. Prebuild and run.** The plugin makes every native and Metro edit Loom needs:

```sh
npx expo prebuild
npx expo run:android   # or run:ios
```

**5. Add Loom's types** (TypeScript only): add `"./node_modules/.loom/tsconfig.json"` to `extends` in
`tsconfig.json`; prebuild writes it ([Prop types](/reference/build-tools#prop-types)).

Every plugin option is on [Expo plugin](/reference/expo-plugin).

</template>
<template #tab1>

**1. Add the package**, the Loom release that matches your React Native minor (see
[versions](#loom-and-react-native-versions)):

```sh
npm install react-native-loom
```

**2. Run the setup command** from the app's root:

```sh
npx react-native-loom setup
```

It asks where JavaScript should run, turns on the Loom JS renderer, edits each native, Metro and Babel
file listed under manual setup below, and offers to run `pod install`. Each edit looks for one anchor
in its file, so custom setups work too. When an anchor is missing, that step changes nothing and prints
the edit to make by hand, with a link to this page. Running it again is safe. `--dry-run` shows what it
would change; `--yes` takes the defaults without asking.

**3. Build and run** as usual (`npx react-native run-android`, `run-ios`).

**Manual setup.** Make these edits by hand when `setup` skips a step, or to see what it does.

**Android.** Apply Loom's settings script in `android/settings.gradle`:

```groovy
apply from: file("../node_modules/react-native-loom/integration/android/loom.settings.gradle")
```

and point the React Native Gradle plugin at Loom's tree in `android/app/build.gradle`:

```groovy
react {
  reactNativeDir = file("../../node_modules/.loom/react-native")
}
```

Release builds with R8 (`minifyEnabled`) and `shrinkResources` need no extra keep rules: the settings script and
Loom's classes keep what Loom's native code and startup settings read.

**iOS.** In `ios/Podfile`, load Loom and use its React Native path:

```ruby
require_relative '../node_modules/react-native-loom/integration/ios/loom_pods'
require File.join(Loom.react_native_path(__dir__), 'scripts/react_native_pods')

use_react_native!(
  :path => Loom.react_native_path(__dir__),
  # ...your existing options...
)
```

then run `bundle exec pod install` in `ios/`.

**Metro and the CLI.** Wrap the Metro config in `withLoom`:

```js
// metro.config.js
const {getDefaultConfig, mergeConfig} = require('@react-native/metro-config');
const {withLoom} = require('react-native-loom/integration/metro');

module.exports = withLoom(mergeConfig(getDefaultConfig(__dirname), {}), __dirname);
```

and point the CLI at the same tree:

```js
// react-native.config.js
module.exports = {reactNativePath: './node_modules/.loom/react-native'};
```

**The Loom JS renderer** needs no setting: `withLoom` bundles it.

**View folding.** Add this to the `<application>` element of
`android/app/src/main/AndroidManifest.xml`:

```xml
<meta-data android:name="loom.jsFold" android:value="1" />
```

and, in `ios/<App>/Info.plist`, a `Loom` dictionary with `jsFold` set to true:

```xml
<key>Loom</key>
<dict>
  <key>jsFold</key><true/>
</dict>
```

**The Babel plugin**, which makes Loom state work and folds view trees
([The compiler](/guide/state/compiler)):

```js
// babel.config.js
module.exports = {
  presets: ['module:@react-native/babel-preset'],
  plugins: ['react-native-loom/babel'],
};
```

</template>
</PlatformTabs>

If the app uses Reanimated or `react-native-worklets`, also enable Worklets Bundle Mode. It is required:
[Reanimated](/guide/motion/reanimated#worklets-bundle-mode-is-required).

## Check it

```sh
npx loom validate
```

In the app, `Loom.jsRenderer` reads `'loom'`:

```js
import {Loom} from 'react-native-loom';
console.log(Loom.jsRenderer); // 'loom'
```

## Loom and React Native versions

Loom tracks React Native releases and supports React Native 0.87 and newer. Each React Native minor has
its own Loom release line with the same minor number, and a new React Native minor gets a new Loom
minor. Install the line that matches your app:

```sh
npm install react-native-loom@0.87   # an app on React Native 0.87
```

The peer dependency enforces the match. Within a line, versions are looser:

- **React Native patches.** A patch release Loom hasn't verified yet still works, with a warning, as
  long as it didn't change any file Loom replaces. If it did, `loom materialize` stops and asks you to
  update Loom.
- **Loom patches.** Loom's patch numbers are its own: Loom 0.87.4 can run on React Native 0.87.1.
- **Your own patches.** Patches to `react-native` (patch-package, `pnpm patch`) have no effect on files
  Loom replaces, and `loom materialize` lists them as warnings.

Loom needs Node.js 20 or newer.

## Tests

Jest needs to resolve React Native the same way Metro does:

```js
// jest.config.js
const {loomJestConfig} = require('react-native-loom/integration/metro');

module.exports = {preset: '@react-native/jest-preset', ...loomJestConfig(__dirname)};
```

## Next

- **Pick where JavaScript runs.** It runs on its own thread by default. Set `loom.js=main` in
  `android/gradle.properties` and `ios/Podfile.properties.json` (Expo: `"js": "main"`) to run it on the
  main thread. See [Choosing a mode](/guide/start/modes).
- **Opt into features.** [What Loom can do](/guide/start/capabilities) lists them, each with its guide.
- **See the new props and style types in TypeScript.** `loom setup` makes `tsconfig.json` extend
  `./node_modules/.loom/tsconfig.json`; on Expo, add that to `extends` yourself. It types `paint`, `warp`,
  `transition` and `when`, and accepts native values and signals in styles
  ([Prop types](/reference/build-tools#prop-types)). Without it, React Native's types stay as they are.
- **Every setting** is on [Configuration](/reference/configuration).
