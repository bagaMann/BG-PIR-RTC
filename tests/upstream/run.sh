#!/usr/bin/env bash
# Compile upstream code against simulated timers, sensor values and APS destinations.
set -euo pipefail
cd "$(dirname "$0")"
rev=9c2f404cebf4ee6f5771bb4de4fef6de89f872a7
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
if [ "$#" -gt 0 ]; then
    src=$(realpath "$1")/src
else
    git clone --quiet --filter=blob:none --no-checkout https://github.com/slacky1965/ts0201_tz3000_zed.git "$tmp/upstream"
    git -C "$tmp/upstream" checkout --quiet "$rev" -- src
    src="$tmp/upstream/src"
fi
flags=(-std=c11 -I. -I"$tmp" -I"$src" -I"$src/include" -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast)
sed -n '/^uint16_t app_sensor_get_period()/,/^}/p' "$src/app_sensor.c" > "$tmp/period.inc"
cc "${flags[@]}" test_control.c -o "$tmp/control"
cc "${flags[@]}" test_period.c -o "$tmp/period"
for case_number in 1 2 3 4 5 6 7; do "$tmp/control" "$case_number"; done
"$tmp/period"
