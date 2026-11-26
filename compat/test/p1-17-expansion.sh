#!/bin/sh
#
# P1-17 acceptance: $[...] expansion, ChangeMin/MaxValue, multi-token Key.
#   - $[infostore.*], $[ENV], $[gt.*] expanded in commands by compatd
#   - Exec command receives the expanded value (marker file)
#   - ChangeMinValue/ChangeMaxValue clamp widget values
#   - Key F1 A 1 1 7 {Hello} yields LastString "7Hello"
#
# Usage: compat/test/p1-17-expansion.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-17-runtime}"
SCRIPT="$HERE/p1-17-expand.script"
MARKER=/tmp/nscde-p1-17-exec.txt

fail() {
	printf 'FAIL: %s\n' "$*" >&2
	cleanup
	exit 1
}

cleanup() {
	[ -n "${LABWC_PID:-}" ] && kill "$LABWC_PID" 2>/dev/null
	pkill -f 'compat/build/libfvwmscript' 2>/dev/null
	rm -f "$MARKER"
	rm -rf "$RUNTIME"
}

trap 'cleanup' EXIT INT TERM

[ -x "$BUILD/compatd/compatd" ] || fail "compatd not built; run make compat"
[ -f "$SCRIPT" ] || fail "synthetic script missing"
[ -d "$LABWC_CONF" ] || fail "labwc config missing; run make"

rm -rf "$RUNTIME"
rm -f "$MARKER"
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

XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
NSCDE_WLV_DUMP=1 NSCDE_POC_AUTOKEY=F1 timeout 4 \
	"$BUILD/compatd/compatd" --vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$SCRIPT" >"$RUNTIME/run.log" 2>&1

LOG="$RUNTIME/run.log"

echo "== \$[...] expansion =="
grep -q 'InfoStoreAdd p1_17.copy=hello' "$LOG" ||
	fail "\$[infostore.*] not expanded"
grep -qE 'InfoStoreAdd p1_17.env=/' "$LOG" ||
	fail "\$[ENV] not expanded"
grep -q 'InfoStoreAdd p1_17.gt=Exec Dialog' "$LOG" ||
	fail "\$[gt.*] fallback not applied"
grep -q "exec: echo 'xterm' > $MARKER" "$LOG" ||
	fail "Exec command not expanded"
[ "$(cat "$MARKER" 2>/dev/null)" = "xterm" ] ||
	fail "marker does not contain the expanded terminal name"

echo "== ChangeMinValue / ChangeMaxValue =="
grep -q 'ChangeMinValue 1 = 5 (value=5)' "$LOG" ||
	fail "ChangeMinValue did not raise the value"
grep -q 'ChangeMaxValue 1 = 2 (value=2)' "$LOG" ||
	fail "ChangeMaxValue did not clamp the value"
grep -q 'after-init widget 1 .* value=2' "$LOG" ||
	fail "final value is not 2"

echo "== multi-token Key =="
grep -q "key 0xffbe -> widget 1 signal 1 (last='7Hello')" "$LOG" ||
	fail "key action text not concatenated"
grep -q 'InfoStoreAdd p1_17.last=7Hello' "$LOG" ||
	fail "LastString not delivered"

echo "RESULT: p1-17 acceptance passed (\$[...] expansion, ChangeMin/MaxValue, multi-token Key)"
