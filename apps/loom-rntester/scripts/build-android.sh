#!/bin/bash
# Builds Release APKs of the RNTester app into /Volumes/Data/builds/rntester:
#   stock  stock React Native (Fabric), com.loom.rntester.stock
#   loom   Loom renderer, com.loom.rntester.loom
#   scripts/build-android.sh [stock|loom ...]   (default: stock loom)
#   ARCH=arm64-v8a (default) | x86_64 | armeabi-v7a
set -e
APP="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${LOOM_RNTESTER_OUT:-/Volumes/Data/builds/rntester}
mkdir -p "$OUT"
export REACT_NATIVE_DOWNLOADS_DIR=${REACT_NATIVE_DOWNLOADS_DIR:-/Volumes/Data/rn-downloads}
unset ANDROID_NDK
ARCH=${ARCH:-arm64-v8a}
. "$APP/../../packages/react-native-loom/scripts/build-lock.sh"
loom_build_lock
(cd "$APP" && node scripts/sync-rntester.mjs >/dev/null && npx loom materialize --force >/dev/null)
cd "$APP/android"
COMMON="-PreactNativeArchitectures=$ARCH --console=plain -x lintVitalAnalyzeRelease -x lintVitalReportRelease -x lintVitalRelease"
for flavor in ${@:-stock loom}; do
  rm -rf app/build/generated/assets/react app/build/generated/res/react
  case $flavor in
    stock) env LOOM_RNTESTER_STOCK=1 LOOM_RNTESTER_OUT=$OUT ./gradlew :app:assembleRelease -PrntesterFlavor=stock $COMMON ;;
    loom) env -u LOOM_JS_RENDERER LOOM_RNTESTER_OUT=$OUT ./gradlew :app:assembleRelease -PrntesterFlavor=loom -Ploom.renderer=true -Ploom.js=background -Ploom.compileFromSource=true ${LOOM_RNTESTER_PROFILE:+-Ploom.profile=true} $COMMON ;;
    native) LOOM_JS_RENDERER=fabric LOOM_RNTESTER_OUT=$OUT ./gradlew :app:assembleRelease -PrntesterFlavor=native -Ploom.renderer=true -Ploom.js=background -Ploom.compileFromSource=true $COMMON ;;
    *) echo "unknown flavor $flavor" >&2; exit 1 ;;
  esac
  NAME=rntester-$flavor${LOOM_RNTESTER_PROFILE:+-profile}-$ARCH.apk
  cp "$(find /Volumes/Data/gradle-build/loom-rntester -path "*apk/release/app-release.apk" | head -1)" "$OUT/$NAME"
  echo "BUILT $flavor -> $OUT/$NAME"
done
