# Loom real-world benchmark: how to run it

The app (`apps/loom-bench-app`) is a product-style React Native app (drawer > bottom tabs > native
stacks, Reanimated, gesture-handler v3, bottom sheet, FlashList/LegendList, Skia/SVG/Lottie, WebView,
MMKV, SQLite, TanStack Query, Zustand, a local data server). It measures what a user feels on each
screen. It measures performance only; it does not check behaviour.

Rules the runner follows (from the project owner): release builds installed the way a store installs
them, every launch cold, variants compared back to back and alternating (A B A B), medians and ranges,
nothing tuned to favour Loom, no CI. Results go to `.local/bench/real-world/` at the repo root (not
committed).

## One-time setup

```sh
# 1. The workspace root first: packages/react-native-loom resolves react-reconciler from here
#    (lib/jsRenderer.js), and the monorepo install is what populates the root node_modules.
yarn install --frozen-lockfile

# 2. The app's own tree.
cd apps/loom-bench-app
npm install            # legacy-peer-deps is set in .npmrc (React Native 0.89.0-rc.4 peer ranges)

# 3. Reset Watchman's crawl after the install/move: a stale crawl makes Metro report files that
#    exist (e.g. react/cjs/react.production.js) as missing and the bundle task fails.
watchman watch-del-all

# 4. Materialize the Loom tree (build.sh and the Metro config do it too, but do it once explicitly).
npx loom materialize
```

After changing Loom sources (JS or C++): `npx loom materialize` again before building or before
running the headless tests (they read `node_modules/.loom/react-native`).

## Variants

| variant | what |
|---|---|
| `stock` | stock React Native (Fabric), `LOOM_BENCH_STOCK=1` |
| `js` | Loom renderer + worker, JS on React Native's own JS thread (shipping defaults) |
| `on` | Loom renderer + worker, JS on the main thread |
| `match` | the chat, settings, home and feed screens of the Nucleus bench app (`index.match.js`, `src/match`) with only the libraries they need: platform tabs and stack, LoomList, no splash, network or query cache. Android only; it reports `first_content`, the same point as `committed` there |

Extra variants (one setting changed) are not built unless asked.

JS-renderer arms: the JS renderer is chosen when the app is bundled, Loom's unless the bundle is made with
`LOOM_JS_RENDERER=fabric`, so a comparison with React Native's own JS renderer needs a second build of the `js`
variant bundled that way. The `js` build runs `loom-js`.

## Build

Android (arm64 by default; `ARCH=armeabi-v7a` for a 32-bit phone), APKs land in `.local/bench/real-world/`:

```sh
apps/loom-bench-app/bench/build.sh              # stock js on
apps/loom-bench-app/bench/build.sh stock        # one variant
```

iOS (one variant per call; pods are re-installed because the podspecs read the Loom switches):

```sh
# device build, dev-signed (personal team NRMH46S5JU on Ammar's iPhone), products in .local/bench/real-world/ios-products
DEVELOPMENT_TEAM=NRMH46S5JU apps/loom-bench-app/bench/build-ios.sh stock
DEVELOPMENT_TEAM=NRMH46S5JU apps/loom-bench-app/bench/build-ios.sh js
DEVELOPMENT_TEAM=NRMH46S5JU apps/loom-bench-app/bench/build-ios.sh on
# simulator build, no signing, products in .local/bench/real-world/ios-sim-products
SIMULATOR=1 apps/loom-bench-app/bench/build-ios.sh stock
```

## Run

The runner starts the data server itself (or attaches to one on `--port`, default 8099), resets it
before every launch, installs each variant store-like (Android: baseline profile + `speed-profile`
compile) and primes each once (an uncounted launch that fills SQLite, MMKV and the image cache).

Android (USB or wireless adb; `adb reverse` makes the server reachable as `localhost`):

```sh
node apps/loom-bench-app/bench/run.js --platform android --device <adb serial> \
  --variants stock,js,on --suites tti:home --network wifi --rounds 6
```

iOS (the device reaches the server on the Mac's LAN address; Ammar's iPhone XS Max is
00008020-001D158E02EA002E; never use Aqsa's iPhone):

```sh
node apps/loom-bench-app/bench/run.js --platform ios --device 00008020-001D158E02EA002E \
  --host <Mac LAN ip> --products .local/bench/real-world/ios-products \
  --variants stock,js,on --suites tti:home --network wifi --rounds 6
```

With a free signing team (three apps on the phone), build every variant for one app slot and let the runner install them over
each other, one round per build: `BUNDLE_SLOT=on bench/build-ios.sh <variant>`, then `--slot on`. `--host usb` reaches the Mac
over the cable. With `BENCH_IOS_CONSOLE=1` suites without touches run without XCUITest.

Useful flags: `--suites tti` (cold launch into every screen), `tti:home,chat-thread` (subset),
`feed,chat,search,shop,notes,editor,reader,sheets,dashboard,theme,stress`, `nav-tti`,
`busy:<suite>`, `soak`, `glyphs` (text updates), `balls-reanimated,balls-core` (animation), `mem-control,mem-mount-view,mem-mount-text`,
`scroll:ll-feed` (iOS: the scripted list scroll); `--no-install` (reuse installed apps), `--out file.jsonl`, `--timeout <s>`
(per case, default 180).

Direct launch of a screen or suite without the runner:

```sh
# Android
adb shell am start -S -W -a android.intent.action.VIEW -d 'loombench://screen/home' \
  -n com.loombenchapp.stock/com.loombenchapp.MainActivity --es server http://localhost:8099
adb shell am start -S -W -a android.intent.action.VIEW -d 'loombench://suite/tti' ...
# iOS (launch arguments; the simulator can use http://localhost:8099)
xcrun simctl launch --console-pty <udid> com.loombenchapp.bench.stock -BenchScreen home -BenchServer http://localhost:8099
xcrun devicectl device process launch --device <id> --console com.loombenchapp.bench.stock -- -BenchScreen home -BenchServer http://<ip>:8099
```

## Report

```sh
node apps/loom-bench-app/bench/report.js .local/bench/real-world/<device>-<date>.jsonl [--baseline older.jsonl] [--vs stock]
```

Medians with min-max ranges per variant; a verdict (faster / slower / within noise) only when the
ranges do not overlap; regressions over 5% against the baseline; invalid runs per cell.

## What is measured (native, not JS)

Both platforms write the same vocabulary (`BenchProbe.kt`, `BenchProbe.mm`); `lib/parse.js` turns it
into metrics. All times are ms since process start unless noted.

- `tti.<screen>.in_window|drawn|committed`: cold launch into the screen. A screen is "ready" when its
  first meaningful content is laid out and the JS splash is gone; JS then mounts a 1x1 native view
  `bench-ready:<id>` and native marks when it is in the window, drawn, and when the frame holding it is
  committed (Android: pre-draw, onDraw, `FrameMetrics` end of that frame; iOS: run-loop observers around
  the Core Animation commit). JS timestamps (`js_ready.<id>`) are secondary.
- `nav.<screen>.drawn|committed`: warm navigation / sheet / modal open, from the touch-down (or the
  navigation start) to the draw/commit marks.
- `frames.<step>.p50|p90|p99|max|over32|missed|jankPct`, `cpu.<step>.mainMs|jsMs|totalMs`: windows
  around steps (starting at the first touch for touch steps). On iOS a frame is a display refresh; `frames.glyphs.shown` counts
  those where the text changed.
- `blank.<step>.meanPct`: the share of the list's viewport that no row covers, averaged over the frames.
- `mem.<label>.*`: PSS / native heap / Java heap (Android), phys_footprint (iOS).
- `step.<name>.ms`, `js.<step>.ms`, `launch.total_time_ms` (Android `am start -W`).

A run is invalid (recorded, not dropped, listed in the report) only when it cannot produce a
measurement: crash or hang, a screen never ready within the timeout, a launch that was not COLD, the
driver failed, or the server was unreachable (the runner checks `/health` first).

## Input driver

Steps that need touches are requests: the app logs `[bench] need {...}`, the runner performs the touch
and acknowledges through the server's WebSocket, the app then waits for the step's condition.
Android uses a UIAutomator hierarchy dump to resolve a testID to coordinates and `adb shell input`
for taps, long-presses, swipes, flings, text and keys. The iOS driver (XCUITest) is not implemented
yet: on iOS the `tti` and `prime` suites run; suites with touch steps report the driver error as an
invalid run.

## Layout

- `server/`: data server (`index.js`, deterministic data in `data.js`, procedural images in `images.js`).
- `src/screens/`, `src/nav/`: the app; `src/suites/definitions.ts`: the declarative suites;
  `src/suites/runner.ts`: the in-app suite engine; `src/bench/`: probe wrapper, events, controllers.
- `android/.../BenchProbe.kt`, `ios/LoomBenchApp/BenchProbe.mm`: native marks, frames, CPU, memory.
- `bench/`: `build.sh`, `build-ios.sh`, `run.js`, `report.js`, `lib/`.

## Data server

`node apps/loom-bench-app/server/index.js [--port 8099] [--profile fast|wifi|3g|offline]`

Endpoints: `/health /me /feed?cursor&limit /posts/:id /posts/:id/comments POST /posts/:id/like
/chats /chats/:id/messages?before&limit POST /chats/:id/messages /products?cursor|category
/products/:id /search?q /search/all /notes PUT /notes/:id /notifications /document /pins
/calendar?month /dashboard /users/:id /users/:id/media /img/<seed>/<size>.png?r=<ratio>
/video/sample.mp4`, WebSocket `/ws` (`{type:'start',stream:'chat'|'ticks'|'presence'}`, `{type:'send'}`),
`/control/reset|profile|state|event|ack`. Network profiles (`fast` 5 ms, `wifi` 40 ms +-15, `3g`
300 ms +-100 at 250 KB/s, `offline`) use a seeded jitter PRNG that `/control/reset` rewinds; the active
profile is in every result line and in the `X-Bench-Profile` header.
