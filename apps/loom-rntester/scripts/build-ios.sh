#!/bin/bash
# Builds Release simulator apps of the RNTester app into /Volumes/Data/builds/rntester:
#   stock  stock React Native (Fabric), com.loom.rntester.stock, scheme rntester-legacy
#   loom   Loom renderer, com.loom.rntester.loom, scheme rntester
#   scripts/build-ios.sh [stock|loom ...]   (default: stock loom)
set -e
APP="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${LOOM_RNTESTER_OUT:-/Volumes/Data/builds/rntester}
mkdir -p "$OUT"
export REACT_NATIVE_DOWNLOADS_DIR=${REACT_NATIVE_DOWNLOADS_DIR:-/Volumes/Data/rn-downloads}
export LOOM_RNTESTER_OUT=$OUT
(cd "$APP" && node scripts/sync-rntester.mjs >/dev/null && npx loom materialize --force >/dev/null)
cd "$APP/ios"
for flavor in ${@:-stock loom}; do
  case $flavor in
    stock) ID=com.loom.rntester.stock; SCHEME=rntester-legacy; export LOOM_RNTESTER_STOCK=1; unset LOOM_RENDERER LOOM_JS LOOM_COMPILE_FROM_SOURCE ;;
    loom) ID=com.loom.rntester.loom; SCHEME=rntester; unset LOOM_RNTESTER_STOCK LOOM_JS_RENDERER; export LOOM_RENDERER=true LOOM_JS=background LOOM_COMPILE_FROM_SOURCE=true ;;
    native) ID=com.loom.rntester.native; SCHEME=rntester-native; unset LOOM_RNTESTER_STOCK; export LOOM_RENDERER=true LOOM_JS=background LOOM_COMPILE_FROM_SOURCE=true LOOM_JS_RENDERER=fabric ;;
    *) echo "unknown flavor $flavor" >&2; exit 1 ;;
  esac
  pod install
  xcodebuild -workspace RNTesterApp.xcworkspace -scheme RNTesterApp -configuration Release \
    -sdk iphonesimulator -destination 'generic/platform=iOS Simulator' \
    -derivedDataPath "$OUT/ios-dd-$flavor" \
    RNTESTER_BUNDLE_ID=$ID RNTESTER_SCHEME=$SCHEME ONLY_ACTIVE_ARCH=YES ARCHS=arm64 \
    CODE_SIGNING_ALLOWED=NO
  rm -rf "$OUT/RNTester-$flavor.app"
  cp -R "$OUT/ios-dd-$flavor/Build/Products/Release-iphonesimulator/RNTesterApp.app" "$OUT/RNTester-$flavor.app"
  echo "BUILT $flavor -> $OUT/RNTester-$flavor.app"
done
