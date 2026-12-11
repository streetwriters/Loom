# Expo plugin options

The `react-native-loom` config plugin applies Loom's Android, iOS and Metro edits on every
`npx expo prebuild` and writes the startup settings. Read this page for the meaning and default of
each option.

```json
{
  "expo": {
    "plugins": [
      [
        "react-native-loom",
        {
          "jsRenderer": "loom",
          "snapshot": true,
          "snapshots": {"bundledDir": "loom-snapshots"}
        }
      ]
    ]
  }
}
```

Every option is optional. A wrong type fails the prebuild with a message naming the option. Run
`prebuild` again after changing one.

## Build switches

### `renderer`

Loom's renderer, or plain React Native. See [Configuration](/reference/configuration).

With the renderer on, the plugin sets the iOS build to compile React Native from source and turns off Expo's precompiled modules, because both link React Native's own prebuilt core. Static frameworks (`useFrameworks: "static"` in `expo-build-properties`) build too.

<p class="api-meta"><code>boolean</code> · default <code>true</code></p>

### Source builds of React Native

`expo-build-properties` with `android.buildReactNativeFromSource` adds a second include of `react-native` to `android/settings.gradle`. The plugin removes it after the prebuild, because Loom includes the materialized tree instead, so an app that already builds from source needs no change.

### `js`

Where JavaScript runs. See [Choosing a mode](/guide/start/modes).

<p class="api-meta"><code>&#x27;main&#x27; | &#x27;background&#x27;</code> · default <code>&#x27;background&#x27;</code></p>

### `compileFromSource`

Build Loom from source instead of using the prebuilt.

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

### `releaseProfiling`

Release builds that keep DevTools and tracing.
## Startup settings

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

Written to the manifest (`loom.<name>`) and the `Loom` dictionary of `Info.plist`.

### `jsRenderer`

[The Loom JS renderer](/guide/rendering/js-renderer). `'fabric'` runs React Native's own JS renderer
instead.

<p class="api-meta"><code>'fabric' | 'loom'</code> · default <code>'loom'</code></p>

### `jsFold`

[Folding](/guide/rendering/folding). Has an effect only with `jsRenderer: 'loom'`.

<p class="api-meta"><code>boolean</code> · default <code>true</code></p>

### `snapshot`

[First-screen snapshots](/guide/startup/setup).

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

### `snapshotTrace`

[Snapshot trace](/guide/startup/debugging).

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

### `snapshotIgnoreSystemScheme`

One snapshot for light and dark.
## Bundled snapshots

<p class="api-meta"><code>boolean</code> · default <code>false</code></p>

### `snapshots`

Copies the directory (the output of `loom snapshot pull`) into `android/app/src/main/assets/loom-snapshots` and into the iOS app bundle as the folder reference `loom-snapshots`. The directory must exist. See [Bundled snapshots](/guide/startup/bundled).
<p class="api-meta"><code>&#123;bundledDir: string&#125;</code></p>

## Expo SDK

Every Expo SDK on React Native 0.87 or newer works, through the Loom release for that React Native
minor. See [Getting started](/guide/start/getting-started#loom-and-react-native-versions).
