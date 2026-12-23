#!/usr/bin/env bash
# Fresh-install smoke: does a brand-new app work with a Loom tarball the way the docs say?
#
#   scripts/fresh-install-smoke.sh [options]
#
# For each app (a bare React Native app and an Expo app, both created from scratch) it
#   1. `npm pack`s react-native-loom and the feature packages and installs the tarballs into the app,
#   2. sets Loom up (the getting-started edits; for Expo the config plugin plus `expo prebuild`),
#   3. builds a Release for Android (a device) and iOS (the simulator),
#   4. launches each build and checks that the app renders its screen under the chosen JS renderer and
#      that the log has no LOOM_MARK / LOOM_TRACE lines.
# The apps are created under --work (default: a scratch directory outside the repo) and never inside it.
#
# Options:
#   --work DIR         where apps, the tarball and logs go      (default: ${TMPDIR:-/tmp}/loom-fresh)
#   --apps LIST        rn,expo                                  (default: rn,expo)
#   --platforms LIST   android,ios                              (default: android,ios)
#   --device SERIAL    Android device (adb serial)              (default: $ANDROID_SERIAL, else the only one)
#   --simulator NAME   iOS simulator device name or UDID        (default: the first available iPhone)
#   --rn-version V     React Native version for the bare app    (default: the package's upstream version)
#   --expo TAG         npm tag of the Expo SDK to create from  (default: latest)
#   --js-renderer R    loom or fabric, bundled into the apps    (default: loom)
#   --prebuilt         use the published prebuilts instead of compiling Loom from source
#   --clean            delete an app's native build output once it has been checked (disk is tight)
#   --resume           reuse an app that already exists under --work (skips creation and install)
#
# Hermes: HERMES_TARBALL seeds a cached Hermes download. GRADLE_ARGS adds Gradle arguments (e.g. --offline once the downloads are cached; a slow GitHub tarball
# download of Hermes can otherwise stall a build).
#
# Loom is compiled from source by default (loom.compileFromSource=true) because a prebuilt exists on
# Maven Central only for released Loom versions.
#
# Exit status 0 only if every requested build passed. Results: $WORK/results.txt, logs in $WORK/logs.
set -uo pipefail

PKG="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${TMPDIR:-/tmp}/loom-fresh"
APPS="rn,expo"
PLATFORMS="android,ios"
DEVICE="${ANDROID_SERIAL:-}"
SIM=""
RN_VERSION=""
FROM_SOURCE=true
CLEAN=0
RESUME=0
JS_RENDERER=loom
EXPO_TAG=latest
while [ $# -gt 0 ]; do
  case "$1" in
    --work) WORK="$2"; shift 2 ;;
    --apps) APPS="$2"; shift 2 ;;
    --platforms) PLATFORMS="$2"; shift 2 ;;
    --device) DEVICE="$2"; shift 2 ;;
    --simulator) SIM="$2"; shift 2 ;;
    --rn-version) RN_VERSION="$2"; shift 2 ;;
    --expo) EXPO_TAG="$2"; shift 2 ;;
    --js-renderer) JS_RENDERER="$2"; shift 2 ;;
    --prebuilt) FROM_SOURCE=false; shift ;;
    --clean) CLEAN=1; shift ;;
    --resume) RESUME=1; shift ;;
    -h|--help) sed -n 2,30p "$0"; exit 0 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done

mkdir -p "$WORK/logs"
WORK="$(cd "$WORK" && pwd)"
case "$WORK" in "$PKG"/*|"$(cd "$PKG/../.." && pwd)"/*) echo "--work must be outside the repository" >&2; exit 2 ;; esac
RESULTS="$WORK/results.txt"
: > "$RESULTS"
RN_VERSION="${RN_VERSION:-$(node -p "require('$PKG/overrides.json').upstream.version")}"
export LOOM_JS_RENDERER="$JS_RENDERER" CI=1 npm_config_update_notifier=false npm_config_fund=false npm_config_audit=false
FAILED=0

log() { printf '== %s\n' "$*"; }
record() { printf '%s\n' "$*" | tee -a "$RESULTS"; }
want() { case ",$1," in *",$2,"*) return 0 ;; *) return 1 ;; esac; }
fail() { record "FAIL $*"; FAILED=1; }

# The screen every app shows. It uses the public `react-native-loom` import, so a successful render also
# proves that import resolves in a fresh app; the text names the renderer that is running.
write_screen() {
  cat > "$1" <<'EOF'
import React from 'react';
import {Text, View} from 'react-native';
import {Loom, LoomList, LoomShell, LoomSnapshot, signal} from 'react-native-loom';

const tick = signal(1);
const rows = [{id: 'a', title: 'LOOMSMOKE row'}];

export default function App() {
  const label = `LOOMSMOKE renderer=${Loom.renderer} js=${Loom.jsRenderer} replayed=${LoomSnapshot.isReplayed()} tick=${tick.value}`;
  console.log(label);
  return (
    <View style={{flex: 1, justifyContent: 'center', padding: 24}}>
      <LoomShell id="smoke">
        <Text accessibilityLabel="smoke">{label}</Text>
      </LoomShell>
      <View style={{height: 80}}>
        <LoomList data={rows} keyExtractor={row => row.id} renderItem={({item}) => <Text>{item.title}</Text>} />
      </View>
    </View>
  );
}
EOF
}

# ---------------------------------------------------------------------------------------------------
# 1. Pack
# ---------------------------------------------------------------------------------------------------
log "npm pack"
rm -f "$WORK"/*.tgz "$WORK"/features/*.tgz; mkdir -p "$WORK/features"
(cd "$PKG" && npm pack --pack-destination "$WORK" --silent) > "$WORK/logs/pack.log" 2>&1 || { cat "$WORK/logs/pack.log"; exit 1; }
TARBALL="$(ls "$WORK"/react-native-loom-*.tgz | head -1)"
for feature in list paint startup transitions; do
  (cd "$PKG/../$feature" && npm pack --pack-destination "$WORK/features" --silent) >> "$WORK/logs/pack.log" 2>&1 || { cat "$WORK/logs/pack.log"; exit 1; }
done
FEATURES=("$WORK"/features/*.tgz)
record "packed $(basename "$TARBALL") ($(tar -tzf "$TARBALL" | wc -l | tr -d ' ') files)"
# The tarball must not carry dev-only test files.
if tar -tzf "$TARBALL" | grep -Eq '/(__tests__|android-tests)/|hosts/headless/tests'; then
  fail "tarball contains test files"
fi

# ---------------------------------------------------------------------------------------------------
# 2. Create and set up the apps
# ---------------------------------------------------------------------------------------------------
create_rn() {
  local dir="$WORK/rn"
  if [ "$RESUME" = 1 ] && [ -d "$dir/node_modules/react-native-loom" ]; then return 0; fi
  log "creating the bare React Native $RN_VERSION app"
  rm -rf "$dir"
  (cd "$WORK" && npx --yes @react-native-community/cli@latest init SmokeRn --version "$RN_VERSION" \
    --directory rn --skip-install --skip-git-init --install-pods false --pm npm) > "$WORK/logs/rn-create.log" 2>&1 || return 1
  (cd "$dir" && npm install --legacy-peer-deps && npm install --legacy-peer-deps "$TARBALL" "${FEATURES[@]}") > "$WORK/logs/rn-install.log" 2>&1 || return 1
  log "setting up the bare app (getting-started edits)"
  DIR="$dir" FROM_SOURCE="$FROM_SOURCE" node - > "$WORK/logs/rn-setup.log" 2>&1 <<'EOF' || return 1
const fs = require('fs');
const path = require('path');
const dir = process.env.DIR;
const read = f => fs.readFileSync(path.join(dir, f), 'utf8');
const write = (f, s) => fs.writeFileSync(path.join(dir, f), s);
const need = (ok, what) => { if (!ok) throw new Error('template changed: ' + what); };
const transforms = require(path.join(dir, 'node_modules/react-native-loom/plugin/transforms'));

// android/settings.gradle
let r = transforms.settingsGradle(read('android/settings.gradle'));
need(r.changed, r.warning);
write('android/settings.gradle', r.contents);

// android/app/build.gradle: point the React Native Gradle plugin at the materialized tree
let gradle = read('android/app/build.gradle');
const line = /^[ \t]*\/\/\s*reactNativeDir\s*=.*$/m;
need(line.test(gradle), 'android/app/build.gradle has no reactNativeDir line');
gradle = gradle.replace(line, '    reactNativeDir = file("../../node_modules/.loom/react-native")');
write('android/app/build.gradle', gradle);

// android/gradle.properties: the switches
fs.appendFileSync(path.join(dir, 'android/gradle.properties'),
  `\nloom.renderer=true\nloom.js=background\nloom.compileFromSource=${process.env.FROM_SOURCE}\n`);

// ios/Podfile: React Native's pod scripts and path come from the materialized tree
let pod = read('ios/Podfile');
const requireLine = /^require Pod::Executable\.execute_command\('node'[\s\S]*?\.strip\s*$/m;
need(requireLine.test(pod), 'ios/Podfile has no react_native_pods require');
pod = pod.replace(requireLine,
  "require_relative '../node_modules/react-native-loom/integration/ios/loom_pods'\nrequire File.join(Loom.react_native_path(__dir__), 'scripts/react_native_pods')");
write('ios/Podfile', pod);

// react-native.config.js: autolinking and the CLI read React Native from the materialized tree
write('react-native.config.js', "module.exports = {reactNativePath: './node_modules/.loom/react-native'};\n");

// metro.config.js
let metro = read('metro.config.js');
const exported = /^module\.exports = (.*);$/m;
need(exported.test(metro), 'metro.config.js has no module.exports line');
metro = metro.replace(exported, (_, value) => `const {withLoom} = require('react-native-loom/integration/metro');\n\nmodule.exports = withLoom(${value}, __dirname);`);
write('metro.config.js', metro);
EOF
  write_screen "$dir/App.tsx"
}

create_expo() {
  local dir="$WORK/expo"
  if [ "$RESUME" = 1 ] && [ -d "$dir/node_modules/react-native-loom" ]; then return 0; fi
  log "creating the Expo app"
  rm -rf "$dir"
  (cd "$WORK" && npx --yes create-expo-app@latest smoke-expo --template "blank-typescript@$EXPO_TAG" --no-install --yes && mv smoke-expo expo) > "$WORK/logs/expo-create.log" 2>&1 || return 1
  # Loom 0.89 needs React Native 0.89, and the newest Expo SDK may still pin an older one: move the app to
  # the React Native Loom targets, as an app adopting Loom has to.
  (cd "$dir" && npm install --legacy-peer-deps && npm install --legacy-peer-deps "react-native@$RN_VERSION" "$TARBALL" "${FEATURES[@]}") > "$WORK/logs/expo-install.log" 2>&1 || return 1
  log "setting up the Expo app (config plugin, prebuild)"
  (
    cd "$dir"
    node -e "
      const fs = require('fs');
      const app = JSON.parse(fs.readFileSync('app.json', 'utf8'));
      app.expo.plugins = [...(app.expo.plugins || []), ['react-native-loom', {compileFromSource: $FROM_SOURCE, jsRenderer: '$JS_RENDERER'}]];
      app.expo.android = {...app.expo.android, package: 'com.loomsmoke.expo'};
      app.expo.ios = {...app.expo.ios, bundleIdentifier: 'com.loomsmoke.expo'};
      fs.writeFileSync('app.json', JSON.stringify(app, null, 2));
    "
    npx expo prebuild --no-install --clean
  ) > "$WORK/logs/expo-setup.log" 2>&1 || return 1
  write_screen "$dir/App.tsx"
}

# ---------------------------------------------------------------------------------------------------
# 3. Android
# ---------------------------------------------------------------------------------------------------
adb_() { adb ${DEVICE:+-s "$DEVICE"} "$@"; }

# Launches the installed app and checks the screen.
check_android() {
  local name="$1" pkg="$2" renderer="$3" out="$WORK/logs/$1-android-$3"
  adb_ shell am force-stop "$pkg"
  adb_ logcat -c
  adb_ shell monkey -p "$pkg" -c android.intent.category.LAUNCHER 1 > /dev/null 2>&1
  sleep 12
  adb_ shell uiautomator dump /sdcard/loom-smoke.xml > /dev/null 2>&1
  adb_ pull /sdcard/loom-smoke.xml "$out-ui.xml" > /dev/null 2>&1
  adb_ logcat -d > "$out-logcat.txt" 2>&1
  local pid; pid="$(adb_ shell pidof "$pkg" | tr -d '\r')"
  local ok=1
  [ -n "$pid" ] || { fail "$name android $renderer: the app is not running"; ok=0; }
  grep -q "renderer=loom js=$renderer" "$out-ui.xml" 2>/dev/null || { fail "$name android $renderer: screen does not show 'renderer=loom js=$renderer'"; ok=0; }
  [ "$renderer" != loom ] || grep -q "LOOMSMOKE row" "$out-ui.xml" 2>/dev/null || { fail "$name android $renderer: the LoomList row is missing"; ok=0; }
  if grep -E "LOOM_MARK|LOOM_TRACE" "$out-logcat.txt" > "$out-loomlines.txt"; then
    fail "$name android $renderer: $(wc -l < "$out-loomlines.txt" | tr -d ' ') LOOM_ log lines (see $out-loomlines.txt)"; ok=0
  fi
  if grep -E "FATAL EXCEPTION|Fatal signal" "$out-logcat.txt" > /dev/null; then fail "$name android $renderer: crash in the log"; ok=0; fi
  [ "$ok" = 1 ] && record "PASS $name android jsRenderer=$renderer"
}

build_android() {
  local name="$1" dir="$WORK/$1" pkg="$2"
  log "$name: Android Release build"
  # A cached Hermes tarball (HERMES_TARBALL) saves the slow GitHub download; use with GRADLE_ARGS=--offline.
  if [ -n "${HERMES_TARBALL:-}" ]; then
    mkdir -p "$dir/node_modules/.loom/react-native/sdks/download" && cp "$HERMES_TARBALL" "$dir/node_modules/.loom/react-native/sdks/download/hermes.tar.gz"
  fi
  local abi; abi="$(adb_ shell getprop ro.product.cpu.abi | tr -d '\r')"
  # A second attempt: the build downloads Hermes, Boost and others, and a dropped connection is not a Loom failure.
  (cd "$dir/android" && { ./gradlew :app:assembleRelease -PreactNativeArchitectures="$abi" --console=plain ${GRADLE_ARGS:-} \
    || ./gradlew :app:assembleRelease -PreactNativeArchitectures="$abi" --console=plain ${GRADLE_ARGS:-}; }) > "$WORK/logs/$name-android-build.log" 2>&1 \
    || { fail "$name android: Gradle build failed (see logs/$name-android-build.log)"; return; }
  local apk; apk="$(ls "$dir"/android/app/build/outputs/apk/release/*.apk | head -1)"
  adb_ uninstall "$pkg" > /dev/null 2>&1
  adb_ install -r "$apk" > "$WORK/logs/$name-android-install.log" 2>&1 || { fail "$name android: install failed"; return; }
  node "$PKG/bin/loom.js" check-apk "$apk" >> "$RESULTS" || fail "$name android: check-apk found missing native names"
  check_android "$name" "$pkg" "$JS_RENDERER"
  adb_ uninstall "$pkg" > /dev/null 2>&1
  if [ "$CLEAN" = 1 ]; then rm -rf "$dir/android/app/build" "$dir/android/.gradle" "$dir/node_modules/.loom/react-native/ReactAndroid/build" 2>/dev/null; fi
}

# ---------------------------------------------------------------------------------------------------
# 4. iOS (simulator)
# ---------------------------------------------------------------------------------------------------
simulator_udid() {
  if [ -n "$SIM" ]; then
    if printf '%s' "$SIM" | grep -Eq '^[0-9A-F-]{36}$'; then echo "$SIM"; return; fi
    xcrun simctl list devices available | grep -F "$SIM (" | head -1 | sed -E 's/.*\(([0-9A-F-]{36})\).*/\1/'
  else
    xcrun simctl list devices available | grep -E "iPhone" | head -1 | sed -E 's/.*\(([0-9A-F-]{36})\).*/\1/'
  fi
}

check_ios() {
  local name="$1" bundle="$2" renderer="$3" udid="$4" out="$WORK/logs/$1-ios-$3"
  xcrun simctl terminate "$udid" "$bundle" > /dev/null 2>&1
  : > "$out-log.txt"
  xcrun simctl spawn "$udid" log stream --style compact --predicate 'eventMessage CONTAINS "LOOM_"' > "$out-log.txt" 2>&1 &
  local logger=$!
  sleep 2
  xcrun simctl launch "$udid" "$bundle" > "$out-launch.txt" 2>&1
  sleep 12
  xcrun simctl io "$udid" screenshot "$out.png" > /dev/null 2>&1
  local running=1
  # Into a variable first: `grep -q` closing the pipe early would fail the pipeline under pipefail.
  local services; services="$(xcrun simctl spawn "$udid" launchctl list 2>/dev/null)"
  case "$services" in *"UIKitApplication:$bundle"*) ;; *) running=0 ;; esac
  kill "$logger" > /dev/null 2>&1; wait "$logger" > /dev/null 2>&1
  local ok=1
  [ "$running" = 1 ] || { fail "$name ios $renderer: the app is not running"; ok=0; }
  if grep -E "LOOM_MARK|LOOM_TRACE" "$out-log.txt" > "$out-loomlines.txt"; then
    fail "$name ios $renderer: LOOM_ log lines (see $out-loomlines.txt)"; ok=0
  fi
  [ "$ok" = 1 ] && record "PASS $name ios jsRenderer=$renderer (screenshot: $out.png)"
}

build_ios() {
  local name="$1" dir="$WORK/$1" scheme="$2" bundle="$3"
  log "$name: iOS simulator Release build"
  local udid; udid="$(simulator_udid)"
  [ -n "$udid" ] || { fail "$name ios: no simulator found"; return; }
  xcrun simctl boot "$udid" > /dev/null 2>&1
  local project
  if grep -qs '"useCocoaPods": false' "$dir/app.json"; then
    # Swift Package Manager (Expo's default): the scheme links Loom's core before the build.
    project=(-project "$(ls -d "$dir"/ios/*.xcodeproj | head -1)")
  else
    (cd "$dir/ios" && LOOM_COMPILE_FROM_SOURCE="$FROM_SOURCE" LOOM_RENDERER=true LOOM_JS=background pod install) > "$WORK/logs/$name-ios-pods.log" 2>&1 \
      || { fail "$name ios: pod install failed (see logs/$name-ios-pods.log)"; return; }
    project=(-workspace "$(ls -d "$dir"/ios/*.xcworkspace | head -1)")
  fi
  CCACHE_CONFIGPATH="${CCACHE_CONFIGPATH:-$HOME/Library/Preferences/ccache/ccache.conf}" \
  xcodebuild "${project[@]}" -scheme "$scheme" -configuration Release \
    -destination "generic/platform=iOS Simulator" -derivedDataPath "$dir/ios/dd" \
    CODE_SIGNING_ALLOWED=NO build > "$WORK/logs/$name-ios-build.log" 2>&1 \
    || { fail "$name ios: xcodebuild failed (see logs/$name-ios-build.log)"; return; }
  local app; app="$(ls -d "$dir"/ios/dd/Build/Products/Release-iphonesimulator/*.app | head -1)"
  xcrun simctl uninstall "$udid" "$bundle" > /dev/null 2>&1
  xcrun simctl install "$udid" "$app" || { fail "$name ios: install failed"; return; }
  check_ios "$name" "$bundle" "$JS_RENDERER" "$udid"
  xcrun simctl uninstall "$udid" "$bundle" > /dev/null 2>&1
  if [ "$CLEAN" = 1 ]; then rm -rf "$dir/ios/dd" "$dir/ios/Pods"; fi
}

# ---------------------------------------------------------------------------------------------------
# Run
# ---------------------------------------------------------------------------------------------------
if want "$PLATFORMS" android && [ -z "$DEVICE" ]; then
  DEVICE="$(adb devices | awk 'NR>1 && $2=="device" {print $1}' | head -1)"
  [ -n "$DEVICE" ] || { echo "no Android device; pass --device or --platforms ios" >&2; exit 2; }
fi

if want "$APPS" rn; then
  if create_rn; then
    want "$PLATFORMS" android && build_android rn com.smokern
    want "$PLATFORMS" ios && build_ios rn SmokeRn org.reactjs.native.example.SmokeRn
  else
    fail "rn: creating or setting up the app failed (see logs/rn-*.log)"
  fi
fi
if want "$APPS" expo; then
  if create_expo; then
    want "$PLATFORMS" android && build_android expo com.loomsmoke.expo
    want "$PLATFORMS" ios && build_ios expo "$(ls "$WORK/expo/ios" | grep '\.xcodeproj$' | sed 's/\.xcodeproj//' | head -1)" com.loomsmoke.expo
  else
    fail "expo: creating or setting up the app failed (see logs/expo-*.log)"
  fi
fi

echo
cat "$RESULTS"
if [ "$FAILED" = 0 ]; then echo "fresh-install smoke: all passed"; else echo "fresh-install smoke: FAILED"; fi
exit "$FAILED"
