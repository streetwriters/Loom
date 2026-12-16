#!/usr/bin/env bash
# Prepare the RN build tree: clean facebook/react-native at v<upstream> + Loom overrides + the build-only
# Package.swift patch. RN's release scripts (Gradle publish, iOS prebuild) only exist in the monorepo,
# not in the npm package.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/tools/prebuild/casefs.sh"
WORK="${LOOM_PREBUILD_DIR:-$ROOT/.local/cs}"; loom_require_case_sensitive "$WORK"
SRC="$WORK/rn-src"
VERSION="$(node -p "require('$ROOT/packages/react-native-loom/overrides.json').upstream.version")"
if [ ! -d "$SRC/.git" ]; then
  mkdir -p "$WORK"
  git clone --depth 1 --branch "v$VERSION" https://github.com/facebook/react-native.git "$SRC"
fi
# A clone made for an earlier release has only that tag (depth 1).
git -C "$SRC" rev-parse -q --verify "refs/tags/v$VERSION" >/dev/null || git -C "$SRC" fetch -q --depth 1 origin tag "v$VERSION"
git -C "$SRC" checkout -q --force "v$VERSION"
git -C "$SRC" clean -fdq -e node_modules -e .build -e third-party -e .cxx -e build
git -C "$SRC" reset -q --hard "v$VERSION"
(cd "$SRC" && yarn install --frozen-lockfile)
node "$ROOT/packages/react-native-loom/bin/loom.js" overlay --monorepo "$SRC" --no-rn-tester
# SwiftPM prebuild: define Loom's macros from RCT_LOOM_*_IOS (Package.swift is not in the npm package).
git -C "$SRC" apply "$ROOT/tools/prebuild/package-swift-loom.patch"
# The iOS prebuild names ReactCommon/yoga/yoga as yoga/Yoga, which only resolves on a case-insensitive disk.
sed -i '' "s#link('ReactCommon/yoga/Yoga', 'ReactCommon/yoga/Yoga')#link('ReactCommon/yoga/yoga', 'ReactCommon/yoga/yoga')#" \
  "$SRC/packages/react-native/scripts/ios-prebuild/setup.js"
# Its include-health check knows the SDK's include roots by name and lacks pthread/ (<pthread/qos.h>).
sed -i '' "s#^  'os',\$#  'os',\\
  'pthread',#" "$SRC/packages/react-native/scripts/ios-prebuild/headers-inventory.js"
