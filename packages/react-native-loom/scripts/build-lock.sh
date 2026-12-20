# Sourced by the app build scripts. Builds that share React Native's download directory (and its JS bundle caches)
# run one at a time, and an archive a killed download left truncated is removed before Gradle trusts it.
#   loom_build_lock    waits for the lock, holds it until the script exits
loom_build_lock() {
  local lock="${LOOM_BUILD_LOCK:-/Volumes/Data/loom-build.lock}"
  until mkdir "$lock" 2>/dev/null; do
    local owner
    owner=$(cat "$lock/pid" 2>/dev/null || true)
    if [ -n "$owner" ] && ! kill -0 "$owner" 2>/dev/null; then
      rm -rf "$lock"
      continue
    fi
    sleep 5
  done
  echo $$ > "$lock/pid"
  trap 'rm -rf "'"$lock"'"' EXIT
  local downloads="${REACT_NATIVE_DOWNLOADS_DIR:-}"
  if [ -n "$downloads" ] && [ -d "$downloads" ]; then
    for archive in "$downloads"/*.tar.gz; do
      if [ -e "$archive" ] && ! gzip -t "$archive" 2>/dev/null; then rm -f "$archive"; fi
    done
  fi
}
