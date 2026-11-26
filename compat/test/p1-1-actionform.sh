#!/bin/sh
#
# P1-1 acceptance: the block parser must extract ActionForm's six widgets
# with correct types and attribute both Do commands to widget 4/5 signal 1.
#
# Usage: compat/test/p1-1-actionform.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-1-runtime}"
SCRIPT="$ROOT/vendor/nscde/lib/scripts/ActionForm"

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
[ -x "$BUILD/libfvwmscript/fvwmscript-wl" ] || fail "fvwmscript-wl not built"
[ -f "$SCRIPT" ] || fail "ActionForm not vendored ($SCRIPT)"
[ -d "$LABWC_CONF" ] || fail "labwc config missing; run make"

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME"
chmod 700 "$RUNTIME"

XDG_RUNTIME_DIR="$RUNTIME" \
WAYLAND_DISPLAY= \
WLR_BACKENDS=headless \
WLR_LIBINPUT_NO_DEVICES=1 \
labwc -C "$LABWC_CONF" >"$RUNTIME/labwc.log" 2>&1 &
LABWC_PID=$!

i=0
while [ ! -e "$RUNTIME/wayland-0" ]; do
	i=$((i + 1))
	[ "$i" -gt 100 ] && fail "labwc did not start"
	sleep 0.1
done

XDG_RUNTIME_DIR="$RUNTIME" \
WAYLAND_DISPLAY=wayland-0 \
NSCDE_WLV_DUMP=1 \
timeout 4 "$BUILD/compatd/compatd" \
	--vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$SCRIPT" >"$RUNTIME/run.log" 2>&1

LOG="$RUNTIME/run.log"

grep -q "dump: title='Question' size=400x134 colorset=22" "$LOG" ||
	fail "header not parsed (title/size/colorset)"
grep -q 'unknown_lines=0' "$LOG" ||
	fail "unknown syntax encountered"
grep -q 'dump: widgets=6 ItemDraw=3 PushButton=2 Rectangle=1 other=0' \
	"$LOG" || fail "widget inventory/types mismatch"
grep -q 'widget 4 signal=1 do: \$Action1' "$LOG" ||
	fail "widget 4 signal 1 command missing"
grep -q 'widget 5 signal=1 do: \$Action2' "$LOG" ||
	fail "widget 5 signal 1 command missing"
grep -q "script 'Question': 400x134, 6 widget(s)" "$LOG" ||
	fail "summary line missing"

echo "RESULT: p1-1 acceptance passed (6 widgets, 2 attributed commands)"
