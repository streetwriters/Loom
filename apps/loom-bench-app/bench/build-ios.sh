#!/bin/bash
# Builds one Release iOS app of the three bench/run.js compares. Each gets its own bundle id, so all
# stay installed side by side.
#
#   bench/build-ios.sh stock   com.loombenchapp.bench.stock  stock React Native (Fabric), prebuilt core
#   bench/build-ios.sh js      com.loombenchapp.bench.js     Loom renderer + worker, JS on its own thread
#   bench/build-ios.sh on      com.loombenchapp.bench.on     Loom renderer + worker, JS on the main thread
#
# Environment:
#   DEVELOPMENT_TEAM  signing team (required for a device build; not needed with SIMULATOR=1)
#   SIMULATOR=1       build for the iOS simulator (no signing); products go to ios-sim-products
#   DD_ROOT           DerivedData root (default <repo>/.local/bench/real-world/ios-dd)
#   CONFIGURATION     Xcode configuration (default Release; Debug gives a development build for Metro and the devtools)
#   CLEAN_DD=1        delete the variant's DerivedData after copying the app (saves ~11 GB each)
#   BUNDLE_SLOT       the bundle id suffix, for run.js --slot (default the variant): every variant built for one app slot
#   SKIP_POD=1        reuse the Pods project of the previous run (ignored when it was installed for another variant)
#   XCODE_ARGS        extra xcodebuild arguments (default CODE_SIGN_INJECT_BASE_ENTITLEMENTS=YES so
#                     Instruments can attach to the Release build)
#
# `pod install` runs on every invocation: the Loom switches are read by the podspecs, so the Pods
# project has to match the variant being built. Logs go to $DD_ROOT/build-<variant>.log.
set -o pipefail
CONFIG=${1:?usage: build-ios.sh stock|js|on}
# RN's ccache wrapper otherwise substitutes its own config (no base_dir, 5 GB); point it at the
# machine-wide one so identical compiles hit across worktrees.
export CCACHE_CONFIGPATH="${CCACHE_CONFIGPATH:-$HOME/Library/Preferences/ccache/ccache.conf}"
APP=$(cd "$(dirname "$0")/.." && pwd)
REPO=$(cd "$APP/../.." && pwd)
DD_ROOT=${DD_ROOT:-$REPO/.local/bench/real-world/ios-dd}
mkdir -p "$DD_ROOT"

case $CONFIG in
  stock) export LOOM_BENCH_STOCK=1; LOOM_ENV=(env)
         DEFS="LOOM_BENCH_RENDERER=0 LOOM_BENCH_JS_ON_MAIN=0 LOOM_BENCH_STOCK=1 LOOM_BENCH_VARIANT=stock" ;;
  on)    unset LOOM_BENCH_STOCK; LOOM_ENV=(env loom.renderer=true loom.js=main loom.compileFromSource=true)
         DEFS="LOOM_BENCH_RENDERER=1 LOOM_BENCH_JS_ON_MAIN=1 LOOM_BENCH_STOCK=0 LOOM_BENCH_VARIANT=on" ;;
  js)    unset LOOM_BENCH_STOCK; LOOM_ENV=(env loom.renderer=true loom.js=background loom.compileFromSource=true)
         DEFS="LOOM_BENCH_RENDERER=1 LOOM_BENCH_JS_ON_MAIN=0 LOOM_BENCH_STOCK=0 LOOM_BENCH_VARIANT=js" ;;
  *) echo "unknown variant $CONFIG" >&2; exit 2 ;;
esac

if [ -n "$SIMULATOR" ]; then
  DEST=${DEST:-generic/platform=iOS Simulator}
  SDKDIR=${CONFIGURATION:-Release}-iphonesimulator
  PRODUCTS=$DD_ROOT/../ios-sim-products
  SIGN=(CODE_SIGNING_ALLOWED=NO)
else
  : "${DEVELOPMENT_TEAM:?set DEVELOPMENT_TEAM (or SIMULATOR=1)}"
  DEST=${DEST:-generic/platform=iOS}
  SDKDIR=${CONFIGURATION:-Release}-iphoneos
  PRODUCTS=$DD_ROOT/../ios-products
  SIGN=(DEVELOPMENT_TEAM="$DEVELOPMENT_TEAM" CODE_SIGN_STYLE=Automatic -allowProvisioningUpdates)
fi

LOG=$DD_ROOT/build-$CONFIG.log
cd "$APP" || exit 1
if [ "$CONFIG" != stock ]; then
  node ../../packages/react-native-loom/bin/loom.js materialize --force || exit 1
fi
# `pod install` only when something that feeds the Pods project changed: the variant, the Loom
# switches, the Podfile/lock, a podspec, or a source file a podspec's glob now matches (new and
# removed files change the Pods project, so their names are part of the stamp). Otherwise it
# regenerates the project and header maps and throws away Xcode's incremental build.
# `SKIP_POD=1` skips it, `FORCE_POD=1` runs it regardless.
POD_STAMP=ios/Pods/.loom-pod-stamp
# The variant and Loom switches the Pods project was last installed for: `SKIP_POD` may only reuse a project of the
# same variant (a `js` app linked against `stock` pods builds, but without the Loom renderer).
POD_VARIANT=ios/Pods/.loom-pod-variant
pod_stamp() {
  {
    echo "variant=$CONFIG"
    printf 'env=%s\n' "${LOOM_ENV[@]}"
    shasum ios/Podfile ios/Podfile.lock 2>/dev/null
    find node_modules/.loom/react-native packages/react-native-loom -name '*.podspec' -not -path '*/node_modules/*' 2>/dev/null | LC_ALL=C sort | xargs shasum
    find node_modules/.loom/react-native -maxdepth 2 -name '*.properties' 2>/dev/null | LC_ALL=C sort | xargs shasum
    find node_modules/.loom/react-native packages/react-native-loom -type f \
      \( -name '*.h' -o -name '*.hpp' -o -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.m' -o -name '*.mm' -o -name '*.swift' \) \
      -not -path '*/node_modules/*' 2>/dev/null | LC_ALL=C sort
  } | shasum | cut -d' ' -f1
}
WANT_STAMP=$(pod_stamp)
PODS_INSTALLED=0
WANT_VARIANT="$CONFIG ${LOOM_ENV[*]}"
if [ -n "$SKIP_POD" ]; then
  if [ "$(cat "$POD_VARIANT" 2>/dev/null)" != "$WANT_VARIANT" ]; then
    echo "SKIP_POD ignored: the Pods project was installed for '$(cat "$POD_VARIANT" 2>/dev/null || echo unknown)', not '$WANT_VARIANT'"
  else
    : > "$LOG"; PODS_INSTALLED=1
  fi
fi
if [ -z "$SKIP_POD" ] && [ -z "$FORCE_POD" ] && [ -d ios/Pods/Pods.xcodeproj ] &&
   [ -f "$POD_STAMP" ] && [ "$(cat "$POD_STAMP")" = "$WANT_STAMP" ]; then
  echo "pod install skipped (inputs unchanged)"
  echo "$WANT_VARIANT" > "$POD_VARIANT"
  : > "$LOG"
  PODS_INSTALLED=1
fi
if [ $PODS_INSTALLED -eq 0 ]; then
  (cd ios && "${LOOM_ENV[@]}" pod install) > "$LOG" 2>&1 || { echo "pod install failed, see $LOG"; exit 1; }
  echo "$WANT_STAMP" > "$POD_STAMP"
  echo "$WANT_VARIANT" > "$POD_VARIANT"
fi
cd ios || exit 1
xcodebuild -workspace LoomBenchApp.xcworkspace -scheme LoomBenchApp -configuration ${CONFIGURATION:-Release} \
  -destination "$DEST" -derivedDataPath "$DD_ROOT/dd-$CONFIG" \
  "${SIGN[@]}" \
  PRODUCT_BUNDLE_IDENTIFIER=com.loombenchapp.bench.${BUNDLE_SLOT:-$CONFIG} \
  "GCC_PREPROCESSOR_DEFINITIONS=\$(inherited) $DEFS" \
  ${XCODE_ARGS-CODE_SIGN_INJECT_BASE_ENTITLEMENTS=YES} build >> "$LOG" 2>&1
STATUS=$?
echo "exit $STATUS" >> "$LOG"
[ $STATUS -eq 0 ] || { echo "build failed, see $LOG"; exit $STATUS; }
APP_PATH=$DD_ROOT/dd-$CONFIG/Build/Products/$SDKDIR/LoomBenchApp.app
# Laid out as run.js --products expects: <dir>/<variant>/LoomBenchApp.app.
mkdir -p "$PRODUCTS/$CONFIG"
rm -rf "$PRODUCTS/$CONFIG/LoomBenchApp.app"
cp -R "$APP_PATH" "$PRODUCTS/$CONFIG/LoomBenchApp.app"
echo "built $APP_PATH (copied to $PRODUCTS/$CONFIG)"
# Each DerivedData is ~11 GB; CLEAN_DD=1 drops it once the app is copied out.
if [ -n "$CLEAN_DD" ]; then rm -rf "$DD_ROOT/dd-$CONFIG"; fi
