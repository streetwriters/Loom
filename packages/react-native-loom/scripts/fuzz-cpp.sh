#!/bin/sh
# Builds the libFuzzer targets of hosts/headless with Homebrew LLVM and runs one.
#
#   scripts/fuzz-cpp.sh asan [seconds] [layout|renderer]   # address + undefined
#   scripts/fuzz-cpp.sh tsan [seconds]    # thread (the core, oracle and headless suites under TSan, no fuzzing)
# The checked-in corpus (hosts/headless/fuzz/corpus/<target>) is a minimized seed set; the fuzzer grows its own copy under
# $LOOM_FUZZ_CORPUS (default /Volumes/Data/fuzz-corpus/<target>); crashers go to hosts/headless/fuzz/crashes.
# Re-minimize the seeds with: loom-layout-fuzz -set_cover_merge=1 <fresh dir> <grown corpus>.
set -eu

PKG="$(cd "$(dirname "$0")/.." && pwd)"
REPO="$(cd "$PKG/../.." && pwd)"
LLVM="${LLVM_DIR:-/opt/homebrew/opt/llvm}"
KIND="${1:-asan}"
SECONDS_TO_RUN="${2:-60}"
TARGET="${3:-layout}"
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
  cmake --build "$BUILD" --target loom-core-tests loom-oracle-tests loom-core-headless-tests
  ctest --test-dir "$BUILD" --output-on-failure -R 'loom-core-tests|loom-oracle-tests|loom-core-headless-tests'
else
  cmake --build "$BUILD" --target "loom-$TARGET-fuzz"
  SEEDS="$PKG/hosts/headless/fuzz/corpus/$TARGET"
  CORPUS="${LOOM_FUZZ_CORPUS:-/Volumes/Data/fuzz-corpus/$TARGET}"
  CRASHES="$PKG/hosts/headless/fuzz/crashes"
  mkdir -p "$CORPUS" "$CRASHES" "$SEEDS"
  "$BUILD/loom-$TARGET-fuzz" "$CORPUS" "$SEEDS" -max_total_time="$SECONDS_TO_RUN" -artifact_prefix="$CRASHES/" -max_len=2048
fi
