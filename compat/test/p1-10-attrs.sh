#!/bin/sh
#
# P1-10 acceptance: InputForm attribute completion.
#   - WindowLocaleTitle -> window title "User Input Required"
#   - Hidden flag -> widget 10 not drawn
#   - per-widget Colorset -> widget 2 keeps colorset 20
#   - auto-size uses the locale-effective title -> widget 1 grows from 1x1
#
# Usage: compat/test/p1-10-attrs.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-10-runtime}"
SCRIPT="$ROOT/vendor/nscde/lib/scripts/InputForm"

fail() {
	printf 'FAIL: %s\n' "$*" >&2
	cleanup
	exit 1
}

cleanup() {
	[ -n "${LABWC_PID:-}" ] && kill "$LABWC_PID" 2>/dev/null
	pkill -f 'compat/build/libfvwmscript' 2>/dev/null
	rm -rf "$RUNTIME"
}

trap 'cleanup' EXIT INT TERM

[ -x "$BUILD/compatd/compatd" ] || fail "compatd not built; run make compat"
[ -f "$SCRIPT" ] || fail "InputForm not vendored"
[ -d "$LABWC_CONF" ] || fail "labwc config missing; run make"

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME"
chmod 700 "$RUNTIME"

XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY= \
WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 \
labwc -C "$LABWC_CONF" >"$RUNTIME/labwc.log" 2>&1 &
LABWC_PID=$!

i=0
while [ ! -e "$RUNTIME/wayland-0" ]; do
	i=$((i + 1))
	[ "$i" -gt 100 ] && fail "labwc did not start"
	sleep 0.1
done

# No WindowTitle argument: the window title must come from WindowLocaleTitle.
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
NSCDE_WLV_DUMP=1 timeout 5 "$BUILD/compatd/compatd" \
	--vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$SCRIPT" \
	--args "Prompt Seed" >"$RUNTIME/run.log" 2>&1

LOG="$RUNTIME/run.log"

grep -q "dump: title='User Input Required'" "$LOG" ||
	fail "WindowLocaleTitle not parsed"
grep -q "after-init title='User Input Required'" "$LOG" ||
	fail "window title not applied"
grep -q 'after-init widget 10 hidden=1' "$LOG" ||
	fail "Hidden flag not effective on widget 10"
grep -q 'after-init widget 2 .* colorset=20' "$LOG" ||
	fail "per-widget Colorset 20 not parsed"

W1=$(sed -n 's/.*after-init widget 1 .* size=\([0-9]*\)x\([0-9]*\).*/\1 \2/p' "$LOG" | head -1)
[ -n "$W1" ] || fail "widget 1 size not found"
set -- $W1
WIDTH=$1
HEIGHT=$2
[ "$WIDTH" -gt 100 ] || fail "widget 1 width not grown to the prompt text ($WIDTH)"
[ "$HEIGHT" -gt 10 ] || fail "widget 1 height not grown from 1px ($HEIGHT)"
echo "  widget 1: ${WIDTH}x${HEIGHT}"

echo "RESULT: p1-10 acceptance passed (WindowLocaleTitle, Hidden, Colorset, locale auto-size)"
