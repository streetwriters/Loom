# Getting started

This page sets Loom up in an existing app, with the Loom JS renderer on. Pick your kind of app below;
it takes about five minutes.

## Requirements

- React Native 0.87 or newer on the New Architecture, with Hermes, and the React version that release uses. Install the Loom line with your React Native minor.
- Node.js 20 or newer.
<!--expo-->- Expo: a development build, on the SDK that ships your Loom line's React Native minor ([Expo SDK](/reference/expo-plugin#expo-sdk)). Expo Go does not include Loom.<!--/expo-->
- iOS and Android versions: the same as React Native.
- Reanimated or `react-native-worklets`: Worklets Bundle Mode on ([Reanimated](/docs/motion/reanimated#worklets-bundle-mode-is-required)).

Loom is in alpha, and first-screen snapshots are experimental.

## New app

No app yet? Create one, then follow the steps for its kind. They are the same as for an existing app, with the extra steps a new project needs.

<PlatformTabs :tabs="['React Native CLI', 'Expo']">
<template #tab0>

```sh
npx @react-native-community/cli@latest init MyApp
cd MyApp
npm install react-native-loom
bundle install
npx loom setup
```

`init` picks the latest React Native. To pick another minor, add `--version <minor>` and install the Loom release with the same minor ([versions](#loom-and-react-native-versions)). A new app does not have its CocoaPods installed yet: `bundle install` installs the version its `Gemfile` asks for, and `setup` then runs `pod install` through it. Without that step `setup` reports the `pod install` as one to run by hand.

`setup` changes the Gradle, Podfile, `Info.plist`, Metro (or [Re.Pack's Rspack config](/reference/rspack)), Babel, `tsconfig.json` and `react-native.config.js` files. Optional features are installed the same way, from [Optional features](#optional-features). Then build:

```sh
npx react-native run-android   # or run-ios
```

</template>
<template #tab1>

```sh
npx create-expo-app@latest MyApp --template blank-typescript
cd MyApp
npx expo install react-native-loom
```

Use an Expo SDK that ships a React Native minor Loom supports ([Expo SDK](/reference/expo-plugin#expo-sdk)). A new Expo app has a plugin list but no Metro or Babel config, so add all three, as in [Install](#install):

```json
{"expo": {"plugins": ["react-native-loom"]}}
```

```sh
npx expo customize metro.config.js
```

```js
// babel.config.js
module.exports = function (api) {
  api.cache(true);
  return {presets: ['babel-preset-expo'], plugins: ['react-native-loom/babel']};
};
```

`npx expo prebuild` then creates the `android` and `ios` folders with Loom set up, and `npx expo run:android` or `run:ios` builds.

</template>
</PlatformTabs>

Check it with `npx loom doctor`, and see [Check it](#check-it) for what the app should read.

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
[Choosing a mode](/docs/start/modes).

**3. Create a Metro config** if the project has none. The plugin edits this file and does not create it:

```sh
npx expo customize metro.config.js
```

**4. Add the Babel plugin**, which makes Loom state work and folds view trees
([The compiler](/docs/state/compiler)):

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

**5. Add the optional features** you use ([Optional features](#optional-features)).

**6. Prebuild and run.** The plugin makes the native and Metro edits Loom needs:

```sh
npx expo prebuild
npx expo run:android   # or run:ios
```

**7. Add Loom's types** (TypeScript only): add `"./node_modules/.loom/tsconfig.json"` to `extends` in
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
npx loom setup
```

It asks where JavaScript should run, turns on the Loom JS renderer, edits each native, Metro and Babel
file listed in [Manual setup](/docs/start/manual-setup), and offers to run `pod install`. Each edit looks for one anchor
in its file, so custom setups work too. When an anchor is missing, that step changes nothing and prints
the edit to make by hand, with a link to this page. Running it again is safe. `--dry-run` shows what it
would change; `--yes` takes the defaults without asking.

**3. Add the optional features** you use ([Optional features](#optional-features)).

**4. Build and run** as usual (`npx react-native run-android`, `run-ios`).

**Manual setup.** When `setup` skips a step, or to see what it does, make the edits by hand: [Manual setup](/docs/start/manual-setup).

</template>
</PlatformTabs>

## Package managers

npm, Yarn and pnpm all work. Run Loom's commands through your package manager (`yarn loom materialize`, `pnpm loom materialize`). The `reactNativePath` helper in `react-native.config.js` rebuilds Loom's tree after an install that prunes it, so no `postinstall` script is needed.

### Yarn

Yarn 1 needs nothing. Yarn 2 and newer (Berry) work with `node_modules` installs, which React Native's Gradle, CocoaPods and Metro builds read:

```yaml
# .yarnrc.yml
nodeLinker: node-modules
```

`npx loom setup` (`yarn loom setup`) sets this when it finds Yarn Berry. Delete `.pnp.cjs` and `.pnp.loader.mjs`, run `yarn install`, then run setup again. In a workspace, the setting lives in the repository's root `.yarnrc.yml`: setup looks for `.yarnrc.yml` from the app up to the first folder that holds `yarn.lock` or `.git`, and never in your home folder or above it.

## Optional features

Lists, paint, transitions and startup snapshots are separate packages, each installed from its own guide: [LoomList](/docs/lists/basics#install), [paint](/docs/motion/paint#install), [transitions](/docs/motion/style-transitions#install) and [snapshots](/docs/startup/setup#install). [Feature packages](/reference/settings#feature-packages) describes each.

## Monorepos

Install `react-native-loom` and every `@react-native-loom/*` package in the app's own `package.json`, the app that builds. Loom's tree is written to `node_modules/.loom` next to the `react-native` the app resolves. Keep Metro's `watchFolders` to the folders you need ([Babel and Metro](/reference/build-tools#withloom)).

## Continuous integration

Run `npx loom doctor` in CI: it exits 1 when the app and Loom do not match. Builds download Loom's prebuilt from the GitHub release of your Loom version, and Android keeps it in the Gradle user home (`caches/loom`), so caching that directory covers it. Set `LOOM_RELEASES_URL` to download from a mirror of the releases, or `LOOM_MAVEN_REPOSITORY` to use a Maven repository instead. `node_modules/.loom` is rebuilt from `node_modules` by `loom materialize`, so it needs no caching of its own.

## Check it

```sh
npx loom doctor
```

It checks the installed `react-native` against this Loom, the feature packages' versions, the Android toolchain values React Native asks for, and each setup step, and says what to change. `npx loom validate` checks Loom's overrides against the installed `react-native`.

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
npm install react-native-loom@@@rn@@   # an app on React Native @@rn@@
```

The peer dependency enforces the match. Within a line, versions are looser:

- **React Native patches.** A patch release Loom hasn't verified yet still works, with a warning, as
  long as it didn't change any file Loom replaces. If it did, `loom materialize` stops and asks you to
  update Loom.
- **Loom patches.** Loom's patch numbers are its own: Loom @@rn@@.4 can run on React Native @@rn@@.1.
- **Your own patches.** Patches to `react-native` (patch-package, `pnpm patch`) keep working. For a file
  Loom replaces, Loom applies the patch to its own copy and warns about a hunk that does not fit
  ([Patching React Native](/docs/compatibility/libraries#patching-react-native)).

`npx loom doctor` reports whether your React Native version is one this Loom supports, and which version to move to. [Upgrading React Native](/docs/start/upgrading) lists the steps.

## Turn Loom off or remove it

To build stock React Native without removing anything, set `loom.renderer=false` in `android/gradle.properties` and `"loom.renderer": "false"` in `ios/Podfile.properties.json`<!--expo--> (Expo: the plugin option `"renderer": false`)<!--/expo-->, then rebuild. The app then uses React Native's own artifacts and none of Loom's native code. To bundle React Native's JS renderer too, set `jsRenderer: 'fabric'` ([Choosing a renderer](/docs/rendering/setup)).

To remove Loom, undo the edits `loom setup` made: the Gradle settings and `reactNativeDir` lines, the Podfile lines, `withLoom` in `metro.config.js`, `reactNativePath` in `react-native.config.js`, the Babel plugin and the `tsconfig.json` entry. Then uninstall `react-native-loom` and every `@react-native-loom/*` package, run `pod install` and rebuild.<!--expo--> On Expo, remove the plugin from `app.json` and prebuild again.<!--/expo-->

## Tests

Install Jest's React Native preset (`npm install --save-dev @react-native/jest-preset`). Jest then needs to resolve React Native the same way Metro does:

```js
// jest.config.js
const {loomJestConfig} = require('react-native-loom/integration/metro');

module.exports = {preset: '@react-native/jest-preset', ...loomJestConfig(__dirname)};
```

## Next

- **Pick where JavaScript runs.** It runs on its own thread by default. Set `loom.js=main` in
  `android/gradle.properties` and `ios/Podfile.properties.json`<!--expo--> (Expo: `"js": "main"`)<!--/expo--> to run it on the
  main thread. See [Choosing a mode](/docs/start/modes).
- **Opt into features.** [What Loom can do](/docs/start/capabilities) lists them, each with its guide.
- **Types.** The `tsconfig.json` step adds Loom's props and style types ([Prop types](/reference/build-tools#prop-types)).
- **Turn Loom off or remove it.** See [above](#turn-loom-off-or-remove-it).
- **Every setting** is on [Settings](/reference/settings).
