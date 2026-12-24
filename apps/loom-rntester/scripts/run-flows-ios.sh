#!/bin/bash
# Runs loom-flows on the booted iOS simulator for both flavors and diffs Loom against the Stock baselines.
# usage: scripts/run-flows-ios.sh <out dir> [flow names...]   (UDID in $IOS_UDID)
set -u
cd "$(dirname "$0")/.."
out=$1; shift
udid=${IOS_UDID:?}
mkdir -p "$out"
flows=("$@")
[ ${#flows[@]} -eq 0 ] && flows=($(ls loom-flows/*.yml loom-flows/ios/*.yml | sed 's#loom-flows/##; s#\.yml$##'))
for flavor in ${FLAVORS:-stock loom}; do
  app=com.loom.rntester.$flavor
  case $flavor in stock) scheme=rntester-legacy;; native) scheme=rntester-native;; *) scheme=rntester;; esac
  for n in "${flows[@]}"; do
    f=loom-flows/$n.yml
    log=$out/$(basename $n)-$flavor-snapshots
    xcrun simctl terminate $udid $app >/dev/null 2>&1
    snaps=$(xcrun simctl get_app_container $udid $app data)/Documents/oracle
    rm -rf "$snaps"
    # A flow marked `prelaunch` starts from an app launched outside Maestro: a Maestro launch makes stock lose the
    # header's safe-area inset (see known-stock-bugs.json).
    grep -q '^# prelaunch' $f && xcrun simctl launch $udid $app >/dev/null
    timeout 400 maestro --device $udid test -e APP_ID=$app -e SCHEME=$scheme $f > $out/$(basename $n)-$flavor.maestro 2>&1
    status=$?
    # The flow's end state, laid out for `pixels.mjs diff` (shots/<flavor>/<flow>/0.png).
    shot=$out/shots/$flavor/$(echo $n | tr / _)
    mkdir -p "$shot"; xcrun simctl io $udid screenshot --type=png "$shot/0.png" >/dev/null 2>&1
    if [ $status = 0 ] && grep -q '^# header-inset' $f; then node scripts/header-inset.mjs "$snaps" || status=5; fi
    if [ $status != 0 ] && [ $flavor = stock ] && node -e "process.exit(require('./known-stock-bugs.json')['$(basename $n)'] ? 0 : 1)"; then
      echo "$flavor $n maestro=$status (expected stock failure, see known-stock-bugs.json)"
    else
      echo "$flavor $n maestro=$status"
    fi
    rm -rf "$log"; mkdir -p "$log"; cp -R "$snaps"/. "$log" 2>/dev/null
    if [ $flavor = stock ]; then node scripts/oracle-diff.mjs record ios $log; else node scripts/oracle-diff.mjs diff ios $log | head -4; fi
  done
done
