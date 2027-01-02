#!/usr/bin/env bash
# Turns the local Maven repository of a release (android.sh and ios-publish.sh) into the assets of its GitHub release:
#   loom-android-<version>.tar.gz, loom-android-profiling-<version>.tar.gz   react-android(-profiling), as a Maven
#                                                                            repository, which loom.settings.gradle unpacks
#   *-symbols.zip and the iOS *.tar.gz                                       as they are
#   SHASUMS256.txt                                                           of all of the above
# Usage: release-assets.sh <repository> <version> <output directory>
set -euo pipefail
REPO="$(cd "$1" && pwd)"
VER="$2"
mkdir -p "$3"
OUT="$(cd "$3" && pwd)"
GROUP=io/github/ammarahm-ed
export COPYFILE_DISABLE=1
cd "$REPO"
for pair in react-android:loom-android react-android-profiling:loom-android-profiling; do
  artifact="${pair%%:*}"; name="${pair##*:}"
  dir="$GROUP/$artifact/$VER"
  # A local build may have no profiling variant; the release workflow checks that both are there.
  [ -f "$dir/$artifact-$VER.pom" ] || { echo "no $artifact $VER, skipped"; continue; }
  find "$dir" -type f \( -name '*.pom' -o -name '*.module' -o -name '*.aar' -o -name '*-sources.jar' \) | sort |
    tar -czf "$OUT/$name-$VER.tar.gz" -T -
done
find "$GROUP" -type f \( -name '*-symbols.zip' -o -path "*/react-native-artifacts/$VER/*.tar.gz" \) -exec cp {} "$OUT/" \;
cd "$OUT"
rm -f SHASUMS256.txt
shasum -a 256 -- * > SHASUMS256.txt
