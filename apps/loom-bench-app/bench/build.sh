#!/bin/bash
# Builds the Android release APKs bench/run.js compares, arm64 only, into .local/bench/real-world/
# (repo root, not committed):
#   stock  stock React Native (Fabric) from Maven, no Loom
#   js     Loom renderer + worker, JavaScript on React Native's own JS thread (shipping defaults)
#   match  the screens of the Nucleus bench app with only the libraries they need (index.match.js), as `js` otherwise
#   on     Loom renderer + worker, JavaScript on the main thread
# Each variant has its own application id (com.loombenchapp.<variant>) so all stay installed side by
# side. The unstripped native libraries of each build go to sym-<variant>/ for simpleperf/Perfetto.
#
#   bench/build.sh [variant...]      (default: stock js on)
#   ARCH=armeabi-v7a bench/build.sh  for a 32-bit phone (the Infinix)
set -e
APP="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$(cd "$APP/../.." && pwd)/.local/bench/real-world"
. "$APP/../../packages/react-native-loom/scripts/build-lock.sh"
loom_build_lock
mkdir -p "$OUT"
# The materialized tree is what Gradle/Metro build; a changed override file must reach it even when
# the stamp still matches (cheap: sameFile skips unchanged files).
(cd "$APP" && npx loom materialize --force >/dev/null)
cd "$APP/android"
ARCH=${ARCH:-arm64-v8a}
COMMON=("-PreactNativeArchitectures=$ARCH" --console=plain $GRADLE_EXTRA)
# GRADLE_JVMARGS overrides the daemon JVM arguments for this build (e.g. a larger Metaspace) without touching gradle.properties.
[ -n "${GRADLE_JVMARGS:-}" ] && COMMON+=("-Dorg.gradle.jvmargs=$GRADLE_JVMARGS")
for variant in ${@:-stock js on}; do
  {
    start=$(date +%s)
    # React Native's bundle task does not track files under node_modules, which is where Loom's
    # JavaScript overrides are materialized; drop its outputs so every build re-bundles.
    rm -rf app/build/generated/assets/react app/build/generated/res/react \
      app/build/generated/sourcemaps/react app/build/intermediates/sourcemaps/react
    # The cached list of linked libraries does not know the variant: stock links none of Loom's packages.
    rm -rf build/generated/autolinking
    case $variant in
      stock) env LOOM_BENCH_STOCK=1 ./gradlew :app:assembleRelease -PbenchVariant=stock "${COMMON[@]}" ;;
      js) ./gradlew :app:assembleRelease -PbenchVariant=js -Ploom.js=background -Ploom.renderer=true -Ploom.compileFromSource=true "${COMMON[@]}" ;;
      jsprof) ./gradlew :app:assembleRelease -PbenchVariant=jsprof -Ploom.js=background -Ploom.renderer=true -Ploom.profile=true -Ploom.compileFromSource=true "${COMMON[@]}" ;;
      jsold) ./gradlew :app:assembleRelease -PbenchVariant=jsold -Ploom.js=background -Ploom.renderer=true -Ploom.compileFromSource=true "${COMMON[@]}" ;;
      match) env LOOM_BENCH_MATCH=1 ./gradlew :app:assembleRelease -PbenchVariant=match -Ploom.js=background -Ploom.renderer=true -Ploom.compileFromSource=true "${COMMON[@]}" ;;
      on) ./gradlew :app:assembleRelease -PbenchVariant=on -Ploom.js=main -Ploom.renderer=true -Ploom.compileFromSource=true "${COMMON[@]}" ;;
      *) echo "unknown variant $variant" >&2; exit 1 ;;
    esac
    cp app/build/outputs/apk/release/app-release.apk "$OUT/app-$variant.apk"
    rm -rf "$OUT/sym-$variant"
    mkdir -p "$OUT/sym-$variant"
    libs=$(find app/build/intermediates/merged_native_libs/release -type d -path "*$ARCH" | head -1)
    cp "$libs"/*.so "$OUT/sym-$variant/"
    echo "BUILT $variant in $(( $(date +%s) - start ))s -> $OUT/app-$variant.apk"
  }
done
