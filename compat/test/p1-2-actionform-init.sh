#!/bin/sh
#
# P1-2 acceptance: ActionForm's Init block must execute — variables set
# from script arguments, If/Else branches taken, GetOutput pipelines
# evaluated, and widget/window properties updated.
#
# Usage: compat/test/p1-2-actionform-init.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-2-runtime}"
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
timeout 5 "$BUILD/compatd/compatd" \
	--vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$SCRIPT" \
	--args "Proceed OK Cancel Demo Nop Nop" >"$RUNTIME/run.log" 2>&1

LOG="$RUNTIME/run.log"

grep -q "init: Set \$TaskText = 'Proceed'" "$LOG" ||
	fail "GetScriptArgument 1 not applied"
grep -q "init: Set \$OkStr = 'OK'" "$LOG" ||
	fail "GetScriptArgument 2 not applied"
grep -q "init: ChangeWindowTitle = 'Demo'" "$LOG" ||
	fail "If/ChangeWindowTitle branch failed"
grep -q "init: Set \$Txt1 = 'Proceed'" "$LOG" ||
	fail "GetOutput fold pipeline failed"
grep -q 'init: HideWidget 2' "$LOG" ||
	fail "If/Else branch (HideWidget 2) failed"
grep -q 'after-init title=.Demo.' "$LOG" ||
	fail "window title not updated"
grep -q "after-init widget 1 hidden=0 title='Proceed' pos=64,30" "$LOG" ||
	fail "widget 1 title/position not updated"
grep -q "after-init widget 2 hidden=1" "$LOG" ||
	fail "widget 2 not hidden"
grep -q "after-init widget 4 hidden=0 title='OK'" "$LOG" ||
	fail "OK button title not applied"
grep -q "after-init widget 5 hidden=0 title='Cancel'" "$LOG" ||
	fail "Cancel button title not applied"
grep -q 'init: done' "$LOG" ||
	fail "Init interpreter did not finish"

echo "RESULT: p1-2 acceptance passed (Init executed: vars, If/Else, GetOutput, widget updates)"
