#!/bin/bash
# End-to-end snapshot lifecycle check on a device: capture, replay with hydration, no duplicate views,
# and the mismatch policy (a mismatch drops the snapshot; the next launch recaptures it).
#
#   bench/snapshot-check.sh android     # Infinix via adb (DEVICE=<serial>, default 095986941J001178)
#   bench/snapshot-check.sh ios         # the booted simulator (SIM=<udid>)
#   SCREEN=ll-feed LIST_ARM=loom-images bench/snapshot-check.sh ...   # a LoomList screen and its row arm
#
# The app must be installed already (bench/build.sh js / bench/build-ios.sh). Prints PASS/FAIL per
# assertion and exits nonzero on any FAIL. Traces come from `debug.loom.snapshot_trace` (logcat tag
# Loom) and the `LoomSnapshotTrace` launch argument (os_log).
set -uo pipefail

PLATFORM=${1:?usage: snapshot-check.sh <android|ios>}
SCREEN=${SCREEN:-notes}
SERVER=${SERVER:-http://localhost:8099}
WAIT=${WAIT:-9}
FAILS=0
OUT=$(mktemp -d)

pass() { echo "PASS  $1"; }
fail() { echo "FAIL  $1"; FAILS=$((FAILS + 1)); }
expect() { # name, file, pattern
  if grep -Eq "$3" "$2"; then pass "$1"; else fail "$1 (no match for: $3)"; fi
}
expect_not() {
  if grep -Eq "$3" "$2"; then fail "$1 (unexpected: $3)"; else pass "$1"; fi
}
same() { # name, a, b
  if [ -n "$2" ] && [ "$2" = "$3" ]; then pass "$1 ($2 = $3)"; else fail "$1 ($2 vs $3)"; fi
}

if [ "$PLATFORM" = "android" ]; then
  DEVICE=${DEVICE:-095986941J001178}
  PKG=${LOOM_PKG:-com.loombenchapp.js}
  ADB=(adb -s "$DEVICE")
  "${ADB[@]}" shell setprop debug.loom.snapshot 1
  "${ADB[@]}" shell setprop debug.loom.snapshot_trace 1
  "${ADB[@]}" shell setprop debug.loom.js_renderer loom
  "${ADB[@]}" shell setprop debug.loom.js_fold 1
  [ -n "${LIST_ARM:-}" ] && "${ADB[@]}" shell setprop debug.loom.bench_list_arm "$LIST_ARM"
  # A release build is not debuggable (no run-as): clearing the app's data also clears its snapshots.
  clear_snapshots() { "${ADB[@]}" shell pm clear "$PKG" > /dev/null; }
  # launch <log> [variant]: cold start into the screen; leaves the logcat in <log>, the view count in $COUNT.
  launch() {
    local log="$1" variant="${2:-0}"
    "${ADB[@]}" shell am force-stop "$PKG"
    "${ADB[@]}" logcat -c
    "${ADB[@]}" shell am start -a android.intent.action.VIEW -d "loombench://screen/$SCREEN" \
      -n "$PKG/com.loombenchapp.MainActivity" --es server "$SERVER" --ez freezePresence true \
      --ei snapshotVariant "$variant" > /dev/null
    sleep "$WAIT"
    "${ADB[@]}" logcat -d -s Loom:W > "$log" 2>&1
    COUNT=$("${ADB[@]}" shell dumpsys activity top | python3 -c '
import re, sys
text = sys.stdin.read()
block = [b for b in re.split(r"^TASK ", text, flags=re.M) if "'"$PKG"'" in b and "mResumed=true" in b]
lines = block[0].split("View Hierarchy:", 1)[1].split("\n") if block and "View Hierarchy:" in block[0] else []
# Views React created carry a tag id (`#<hex>`); id-less ones belong to the window or a library.
print(sum(1 for l in lines[1:] if re.match(r"^\s*[\w$]+(\.[\w$]+)+\{", l) and re.search(r" #[0-9a-f]+", l)))')
  }
else
  SIM=${SIM:-booted}
  PKG=${LOOM_PKG:-com.loombenchapp.bench.js}
  DATA=$(xcrun simctl get_app_container "$SIM" "$PKG" data) || { echo "app $PKG not installed" >&2; exit 2; }
  clear_snapshots() { rm -rf "$DATA/Library/Caches/loom-snapshots"; }
  launch() {
    local log="$1" variant="${2:-0}" shot=7000
    xcrun simctl terminate "$SIM" "$PKG" > /dev/null 2>&1
    rm -f "$DATA"/Library/Caches/shot-*.txt "$DATA"/Library/Caches/shot-*.png
    : > "$log"
    xcrun simctl spawn "$SIM" log stream --level debug --predicate 'eventMessage CONTAINS "LOOM_"' > "$log" 2>&1 &
    local streamer=$!
    sleep 2
    xcrun simctl launch "$SIM" "$PKG" -BenchScreen "$SCREEN" -BenchServer "$SERVER" -BenchShots "$shot" \
      -LoomSnapshot 1 -LoomSnapshotLaunchKey "loombench://screen/$SCREEN" -LoomSnapshotTrace 1 -LoomJsRenderer loom -LoomJsFold YES -BenchSnapshotVariant "$variant" \
      ${LIST_ARM:+-BenchListArm "$LIST_ARM"} > /dev/null
    local waited=0
    while [ ! -f "$DATA/Library/Caches/shot-$shot.txt" ] && [ "$waited" -lt 30 ]; do sleep 1; waited=$((waited + 1)); done
    sleep 3
    kill "$streamer" 2> /dev/null
    wait "$streamer" 2> /dev/null
    COUNT=$(grep -Ec '^[[:space:]|]*<[A-Za-z_]+: 0x' "$DATA/Library/Caches/shot-$shot.txt" 2> /dev/null || echo 0)
  }
fi

echo "== capture launch =="
clear_snapshots
launch "$OUT/capture.log"
FIRST_COUNT=$COUNT
expect "first launch is a miss" "$OUT/capture.log" 'LOOM_TRACE load miss'
sleep 2

echo "== replay launch =="
launch "$OUT/replay.log"
expect "load hit" "$OUT/replay.log" 'LOOM_TRACE load hit'
expect "replay hydration=yes" "$OUT/replay.log" 'LOOM_TRACE replay done .*hydration=yes'
expect "first-frame mark" "$OUT/replay.log" 'LOOM_MARK snapshot_first_frame'
if grep -Eo 'commitHydratedContainer instances=[0-9]+' "$OUT/replay.log" | grep -Eq 'instances=[1-9]'; then
  pass "adopt count > 0"
else fail "adopt count > 0"; fi
same "no duplicate views after replay" "$FIRST_COUNT" "$COUNT"

echo "== forced mismatch =="
launch "$OUT/m1.log" 1
expect "mismatch traced" "$OUT/m1.log" 'hydration mismatch'
expect "snapshot dropped at the mismatch" "$OUT/m1.log" 'snapshot dropped'
same "no duplicates after mismatch" "$FIRST_COUNT" "$COUNT"
launch "$OUT/m2.log" 1
expect "launch after a mismatch is a miss" "$OUT/m2.log" 'load miss'
expect_not "launch after a mismatch does not replay" "$OUT/m2.log" 'hydration=yes'
same "no duplicates on the recapturing launch" "$FIRST_COUNT" "$COUNT"
launch "$OUT/m3.log" 1
expect "next launch replays the recaptured snapshot" "$OUT/m3.log" 'hydration=yes'
same "no duplicates after the recapture" "$FIRST_COUNT" "$COUNT"

echo "logs: $OUT"
if [ "$FAILS" -ne 0 ]; then echo "$FAILS assertion(s) FAILED"; exit 1; fi
echo "all assertions passed"
