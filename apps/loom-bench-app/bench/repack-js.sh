#!/bin/bash
# Swaps a freshly built JavaScript bundle into existing release APKs, for JS-only changes where a full native
# build is not needed. The bundle comes from the app's own Gradle bundle task with the variant's properties, so it
# is the bundle a full build would ship (the same CLI, Metro config, React Native tree and Hermes flags); the native
# side of each APK must match its variant.
#   bench/repack-js.sh <in.apk>=<out.apk> [...]       the variant is read from the input name (app-<variant>.apk)
set -e
APP="$(cd "$(dirname "$0")/.." && pwd)"
cd "$APP"
TMP=$(mktemp -d); mkdir -p "$TMP/assets"
BT=$(ls -d ~/Library/Android/sdk/build-tools/* | sort -V | tail -1)
# Loom's JavaScript overrides reach the bundle through the materialized tree, as in bench/build.sh.
npx loom materialize --force >/dev/null
for spec in "$@"; do
  in=${spec%%=*}; out=${spec#*=}
  variant=$(basename "$in" .apk); variant=${variant#app-}
  case $variant in
    stock) props=(-PbenchVariant=stock); export LOOM_BENCH_STOCK=1 ;;
    js) props=(-PbenchVariant=js -Ploom.js=background -Ploom.renderer=true -Ploom.compileFromSource=true); unset LOOM_BENCH_STOCK ;;
    on) props=(-PbenchVariant=on -Ploom.js=main -Ploom.renderer=true -Ploom.compileFromSource=true); unset LOOM_BENCH_STOCK ;;
    *) echo "cannot tell the variant of $in (expected app-<stock|js|on>.apk)" >&2; exit 2 ;;
  esac
  # React Native's bundle task does not track node_modules/.loom, where Loom's JavaScript is materialized.
  rm -rf android/app/build/generated/assets/react android/app/build/generated/sourcemaps/react
  (cd android && ./gradlew :app:createBundleReleaseJsAndAssets "${props[@]}" --console=plain -q) > "$TMP/bundle-$variant.log" 2>&1 ||
    { tail -30 "$TMP/bundle-$variant.log"; echo "bundle failed for $variant" >&2; exit 1; }
  cp android/app/build/generated/assets/react/release/index.android.bundle "$TMP/assets/index.android.bundle"
  cp "$in" "$TMP/u.apk"
  (cd "$TMP" && zip -q -0 u.apk assets/index.android.bundle)
  "$BT/zipalign" -f -p 4 "$TMP/u.apk" "$TMP/a.apk"
  "$BT/apksigner" sign --ks android/app/debug.keystore --ks-pass pass:android \
    --ks-key-alias androiddebugkey --key-pass pass:android --v4-signing-enabled false --out "$out" "$TMP/a.apk"
  echo "repacked $out ($variant)"
done
rm -rf "$TMP"
