#!/bin/sh
# Builds the libFuzzer targets of hosts/headless with Homebrew LLVM and runs one.
#
#   scripts/fuzz-cpp.sh asan [seconds]    # address + undefined
#   scripts/fuzz-cpp.sh tsan [seconds]    # thread (the oracle suite under TSan, no fuzzing)
# The corpus (small, checked in) lives in hosts/headless/fuzz/corpus/<target>; crashers go to hosts/headless/fuzz/crashes.
set -eu

PKG="$(cd "$(dirname "$0")/.." && pwd)"
REPO="$(cd "$PKG/../.." && pwd)"
LLVM="${LLVM_DIR:-/opt/homebrew/opt/llvm}"
KIND="${1:-asan}"
SECONDS_TO_RUN="${2:-60}"
case "$KIND" in
  asan) SAN="address,undefined" ;;
  tsan) SAN="thread" ;;
  *) echo "usage: fuzz-cpp.sh asan|tsan [seconds]" >&2; exit 2 ;;
esac
APP="${LOOM_APP:-$REPO/apps/loom-bench-app}"
BUILD="${LOOM_BUILD_DIR:-/Volumes/Data/builds/loom-fuzz-$KIND}"
RN_DIR="$BUILD/react-native"

(cd "$APP" && node "$PKG/bin/loom.js" materialize --out "$RN_DIR")

cmake -S "$PKG/hosts/headless" -B "$BUILD" -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_C_COMPILER="$LLVM/bin/clang" -DCMAKE_CXX_COMPILER="$LLVM/bin/clang++" \
  -DLOOM_REACT_NATIVE_DIR="$RN_DIR" -DLOOM_SANITIZE="$SAN" -DLOOM_FUZZ=ON
if [ "$KIND" = tsan ]; then
  cmake --build "$BUILD" --target loom-oracle-tests loom-core-headless-tests
  ctest --test-dir "$BUILD" --output-on-failure
else
  cmake --build "$BUILD" --target loom-layout-fuzz
  CORPUS="$PKG/hosts/headless/fuzz/corpus/layout"
  CRASHES="$PKG/hosts/headless/fuzz/crashes"
  mkdir -p "$CORPUS" "$CRASHES"
  "$BUILD/loom-layout-fuzz" "$CORPUS" -max_total_time="$SECONDS_TO_RUN" -artifact_prefix="$CRASHES/" -max_len=2048
fi
