#!/bin/sh
#
# 39-script startup smoke matrix (P2-4).
#
# Runs every vendored NsCDE FvwmScript under one headless labwc session
# with the fvwm3 parser engine, auto-exits after ~700 ms and checks that
# the module completed the handshake and either mapped its window or
# quit cleanly during init. Uses a sandbox HOME.
#
# Usage: compat/test/scripts-smoke.sh [--verbose]
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-smoke-runtime}"
SCRIPTS="$ROOT/vendor/nscde/lib/scripts"
HOME_SANDBOX="$RUNTIME/home"
VERBOSE=${1:-}

[ -x "$BUILD/compatd/compatd" ] || { echo "FAIL: compatd not built" >&2; exit 1; }
[ -d "$LABWC_CONF" ] || { echo "FAIL: labwc config missing" >&2; exit 1; }

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME" "$HOME_SANDBOX/.NsCDE"
chmod 700 "$RUNTIME" "$HOME_SANDBOX"

XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY= \
WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 \
labwc -C "$LABWC_CONF" >"$RUNTIME/labwc.log" 2>&1 &
LABWC_PID=$!
cleanup() {
	kill "$LABWC_PID" 2>/dev/null
	pkill -f 'compat/build/libfvwmscript' 2>/dev/null
	rm -rf "$RUNTIME"
}
trap 'cleanup' EXIT INT TERM

i=0
while [ ! -e "$RUNTIME/wayland-0" ]; do
	i=$((i + 1))
	[ "$i" -gt 100 ] && { echo "FAIL: labwc did not start" >&2; exit 1; }
	sleep 0.1
done

total=0
window=0
quit=0
failed=0
failed_names=""

for f in "$SCRIPTS"/*; do
	name=$(basename "$f")
	total=$((total + 1))
	log="$RUNTIME/$name.log"

	HOME="$HOME_SANDBOX" XDG_RUNTIME_DIR="$RUNTIME" \
	WAYLAND_DISPLAY=wayland-0 NSCDE_POC_AUTOEXIT_MS=700 \
	timeout 6 "$BUILD/compatd/compatd" \
		--vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$f" >"$log" 2>&1
	rc=$?

	if grep -q 'window ready' "$log"; then
		window=$((window + 1))
		[ "$VERBOSE" = "--verbose" ] &&
			echo "OK    $name (window)"
	elif grep -q 'Quit: exiting script' "$log"; then
		quit=$((quit + 1))
		[ "$VERBOSE" = "--verbose" ] &&
			echo "OK    $name (quit in init)"
	else
		failed=$((failed + 1))
		failed_names="$failed_names $name"
		echo "FAIL  $name (rc=$rc)"
		if [ "$VERBOSE" = "--verbose" ]; then
			tail -5 "$log" | sed 's/^/      /'
		fi
	fi
done

echo "smoke: total=$total window=$window quit_in_init=$quit failed=$failed"
[ "$failed" = "0" ] || {
	echo "failed:$failed_names" >&2
	echo "RESULT: smoke matrix FAILED" >&2
	exit 1
}
echo "RESULT: smoke matrix passed (all $total scripts started)"
