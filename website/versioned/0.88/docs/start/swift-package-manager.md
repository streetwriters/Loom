# Swift Package Manager

React Native 0.89 and newer can build an app's iOS side with Swift Package Manager (SPM) instead of CocoaPods. React Native then links prebuilt frameworks and builds no source of its own. Loom works the same way: its React core replaces React Native's in the frameworks the app links, and React Native's Hermes and dependencies stay.

## Set up

Move the app to SPM with React Native's own command, then install Loom:

```sh
npx react-native spm add --deintegrate
npm install react-native-loom
npx loom setup
```

`setup` detects the SPM project. It skips the Podfile, edits the same other files as for CocoaPods, and adds a Loom step to the app's Xcode scheme. Build the app in Xcode or with `npx react-native run-ios`.

That step runs before every build and links Loom's core, so nothing else is needed after `npm install`, a fresh clone, or React Native's own `npx react-native spm update`. `npx loom doctor` reports a core that does not match.

An app that is already on Loom with CocoaPods moves over the same way: run `npx react-native spm add --deintegrate`, then `npx loom setup`.

### `loom.js`

Where JavaScript runs, `main` or `background` (the default), as in [Choosing a mode](/docs/start/modes). Set it in `ios/Podfile.properties.json` or as `LOOM_JS`. With SPM it reaches the runtime through a small generated module, `ios/LoomRuntimeConfig`, that `setup` declares under `swiftpmConfig.modules` in `package.json`. Commit it with the app. Everything else Loom generates for the package graph is under `ios/build`, so reinstalling `node_modules` needs no extra step. Build again after changing it.

### `loom.releaseProfiling`

Links the Release core that keeps DevTools and tracing, in the Release configuration.

### `loom.compileFromSource`

`true` builds Loom's core from source instead of downloading the published one. The step in the scheme builds it with the `Package.swift` that Loom adds to React Native's tree, for the device and the simulator, in Debug and Release, and caches the result by version under `~/Library/Caches/ReactNative/loom-spm`, so other apps on the machine reuse it. The first build takes several minutes. A Release core built this way keeps DevTools and tracing. Without the setting, a version with no published core is built from source the same way. Set it in `ios/Podfile.properties.json` or as `LOOM_COMPILE_FROM_SOURCE`.

### `LOOM_SPM_FROM`

A folder with locally built core tarballs, instead of downloading Loom's published ones. It takes the published names or the `ReactCoreDebug.xcframework.tar.gz` and `ReactCoreRelease.xcframework.tar.gz` that the prebuild writes.

### `loom.renderer`

`false` links React Native's own core and leaves out Loom's library changes. The JS bundle then uses React's renderer by itself, as described in [JS renderer](/docs/rendering/setup).

### `LOOM_MAVEN_REPOSITORY`

A Maven repository to download Loom's core from instead of Loom's GitHub release.

### `LOOM_RELEASES_URL`

The address to download Loom's releases from, for a mirror. The default is `https://github.com/streetwriters/Loom/releases/download`.

## Libraries

A library with a `Package.swift` of its own builds as it does without Loom. For one that has only a podspec, run `npx react-native spm scaffold`, as for any SPM app. Libraries compile against the headers in Loom's core, which keep React Native's public C++ and Objective-C surface.

### Reanimated

For a supported Reanimated, `loom setup` adds a `dependencies` entry to `react-native.config.js`. Autolinking then links a mirrored copy of Reanimated's package, built from `node_modules` with Loom's layout-animations adapter and the feature flags Loom needs, so `node_modules` stays untouched. The rest of the setup is the same as for CocoaPods, including [Worklets Bundle Mode](/docs/motion/reanimated#worklets-bundle-mode-is-required).

## Expo

Set `"useCocoaPods": false` under `ios` in the app config and add `react-native-loom` to `plugins`. `npx expo prebuild` then sets up the Swift Package Manager project with Loom's step in the scheme, and building links Loom's core.

## Not available with SPM

### Re.Pack

Re.Pack's iOS module mixes Swift and Objective-C++ in one target, which React Native's Swift Package Manager support cannot compile, so an app that uses Re.Pack stays on CocoaPods. Bundling with Rspack works the same in either.
