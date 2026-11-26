#!/bin/sh
#
# P1-6 acceptance: widget auto-sizing at init time.
#   - ActionForm OK/Cancel PushButtons: 96x1 -> 96xN (font_h + 12, >= 30)
#   - synthetic icon-only PushButton: 40x0 -> 40x32 (icon 20x22 + 10)
#   - ItemDraw/Rectangle keep their rules (380x20 / 392x1)
#
# Usage: compat/test/p1-6-autoheight.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-6-runtime}"
ACTIONFORM="$ROOT/vendor/nscde/lib/scripts/ActionForm"
ICONSCRIPT="$HERE/p1-6-icon.script"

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

run_script() {
	# $1 = script path, $2 = log file, $3 = optional args
	ARGS=""
	[ $# -ge 3 ] && ARGS="$3"
	XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	NSCDE_WLV_DUMP=1 timeout 4 "$BUILD/compatd/compatd" \
		--vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$1" ${ARGS:+--args "$ARGS"} >"$2" 2>&1
}

echo "== ActionForm buttons =="
run_script "$ACTIONFORM" "$RUNTIME/af.log" "Proceed OK Cancel Demo Nop Nop"
H4=$(sed -n 's/.*after-init widget 4 .* size=96x\([0-9]*\).*/\1/p' "$RUNTIME/af.log" | head -1)
H5=$(sed -n 's/.*after-init widget 5 .* size=96x\([0-9]*\).*/\1/p' "$RUNTIME/af.log" | head -1)
[ -n "$H4" ] || fail "widget 4 height not found"
[ -n "$H5" ] || fail "widget 5 height not found"
[ "$H4" -gt 1 ] || fail "widget 4 height still 1px ($H4)"
[ "$H5" -gt 1 ] || fail "widget 5 height still 1px ($H5)"
[ "$H4" -ge 30 ] || fail "widget 4 height below font+12 ($H4)"
[ "$H5" -ge 30 ] || fail "widget 5 height below font+12 ($H5)"
echo "  OK/Cancel: 96x$H4 / 96x$H5"

echo "== ItemDraw and Rectangle rules =="
grep -q 'after-init widget 1 hidden=0 title=.Proceed. pos=64,30 size=380x20' "$RUNTIME/af.log" ||
	fail "ItemDraw widget 1 size changed unexpectedly"
grep -q 'after-init widget 3 hidden=0 title=.. pos=16,20 size=32x32' "$RUNTIME/af.log" ||
	fail "icon ItemDraw widget 3 size changed unexpectedly"
grep -q 'after-init widget 6 hidden=0 title=.. pos=4,80 size=392x1' "$RUNTIME/af.log" ||
	fail "Rectangle widget 6 size changed unexpectedly"

echo "== icon-only PushButton =="
run_script "$ICONSCRIPT" "$RUNTIME/icon.log"
grep -q 'after-init widget 1 hidden=0 title=.. pos=16,16 size=40x32' "$RUNTIME/icon.log" ||
	fail "icon PushButton not auto-sized to 40x32 (icon 20x22 + 10)"
echo "  icon button: 40x32"

echo "RESULT: p1-6 acceptance passed (font/icon-based auto-sizing)"
