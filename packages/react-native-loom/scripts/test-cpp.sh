#!/bin/sh
# Builds hosts/headless and runs the C++ test suites (loom-core-tests, loom-core-headless-tests and loom-oracle-tests, each
# once per JS-thread mode) through ctest.
#
#   scripts/test-cpp.sh                 # build into <repo>/build/loom-core and run
#   LOOM_APP=apps/loom-compat-app scripts/test-cpp.sh
#   LOOM_BUILD_DIR=/path scripts/test-cpp.sh
#
# The core is built from a materialized react-native tree (pristine react-native plus Loom's overrides,
# test files included): `loom materialize` builds one from the app named by LOOM_APP (default: the bench
# app, which has react-native installed). Third-party libraries are fetched at the versions React Native
# pins on the first run; set LOOM_USE_SYSTEM_DEPS=ON to use system packages instead.
set -eu

PKG="$(cd "$(dirname "$0")/.." && pwd)"
REPO="$(cd "$PKG/../.." && pwd)"
APP="${LOOM_APP:-$REPO/apps/loom-bench-app}"
case "$APP" in /*) ;; *) APP="$REPO/$APP" ;; esac
BUILD="${LOOM_BUILD_DIR:-$REPO/build/loom-core}"
RN_DIR="$BUILD/react-native"

(cd "$APP" && node "$PKG/bin/loom.js" materialize --out "$RN_DIR")

# Reuse the third-party archives a Gradle build of the app already downloaded (boost alone is 140 MB).
CACHE="$APP/node_modules/.loom/react-native/ReactAndroid/build/downloads"
if [ -d "$CACHE" ] && [ "$CACHE" != "$RN_DIR/ReactAndroid/build/downloads" ]; then
  mkdir -p "$RN_DIR/ReactAndroid/build/downloads"
  cp -n "$CACHE"/* "$RN_DIR/ReactAndroid/build/downloads/" 2>/dev/null || true
fi

cmake -S "$PKG/hosts/headless" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DLOOM_REACT_NATIVE_DIR="$RN_DIR" \
  ${LOOM_USE_SYSTEM_DEPS:+-DLOOM_USE_SYSTEM_DEPS=$LOOM_USE_SYSTEM_DEPS}
cmake --build "$BUILD" --target loom-core-tests loom-core-headless-tests loom-oracle-tests loom-platform-tests
if grep -q loom-list-tests "$BUILD/build.ninja"; then cmake --build "$BUILD" --target loom-list-tests; fi
ctest --test-dir "$BUILD" --output-on-failure
