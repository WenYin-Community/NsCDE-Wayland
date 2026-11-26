#!/bin/sh
#
# InputForm acceptance gate (Phase 1).
#
# One script covering the full standalone flow of the real NsCDE InputForm:
#   1. rendering: prompt, TextField with "Seed", icon, buttons, separator
#   2. TextField value semantics: ChangeValue 2 228 -> caret 4
#   3. workaround message chain: Schedule -> SendToModule InputForm ->
#      M_STRING SendString 10 1 workaround -> ChangeColorset 10/2 = 20
#   4. edit + OK: type "Typed" -> GetTitle -> InfoStoreAdd
#      inputform.text "SeedTyped"
#   5. Dismiss: Do $CancelAction (Nop) -> SendSignal 5 2 -> Quit
#
# Usage: compat/test/inputform-gate.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-inputform-gate}"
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

run_bg() {
	# $1 log, rest env assignments
	LOG=$1
	shift
	env "$@" XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
		NSCDE_WLV_DUMP=1 "$BUILD/compatd/compatd" \
		--vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$SCRIPT" \
		--args "Prompt Seed InputDemo stdalone Nop Nop" >"$LOG" 2>&1 &
	CHILD=$!
}

echo "== 1/3 rendering + workaround chain =="
run_bg "$RUNTIME/render.log" "NSCDE_RENDER_ONLY=1"
sleep 2
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/shot.png" 2>/dev/null
kill "$CHILD" 2>/dev/null
wait "$CHILD" 2>/dev/null

grep -q "unknown_lines=0" "$RUNTIME/render.log" ||
	fail "unexpected unknown syntax in InputForm"
grep -q 'ChangeValue 2 = 4' "$RUNTIME/render.log" ||
	fail "ChangeValue not applied"
grep -q 'timer due: SendToModule InputForm SendString 10 1 workaround' \
	"$RUNTIME/render.log" || fail "workaround Schedule did not fire"
grep -q 'SendToModule -> InputForm: SendString 10 1 workaround' \
	"$RUNTIME/render.log" || fail "SendToModule alias routing failed"
grep -q "SendString widget 10 signal 1 last='workaround'" \
	"$RUNTIME/render.log" || fail "M_STRING not parsed"
grep -q 'ChangeColorset 10 = 20' "$RUNTIME/render.log" ||
	fail "ChangeColorset 10 not executed"
grep -q 'ChangeColorset 2 = 20' "$RUNTIME/render.log" ||
	fail "ChangeColorset 2 not executed"
[ -s "$RUNTIME/shot.png" ] || fail "screenshot missing"

python3 - "$RUNTIME/shot.png" <<'PY' || exit 1
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
pixels = img.load()
w, h = img.size
bg = (73, 146, 167)
xs = []
ys = []
for y in range(h):
    for x in range(w):
        if pixels[x, y] == bg:
            xs.append(x)
            ys.append(y)
if not xs:
    print('window background not found', file=sys.stderr)
    sys.exit(1)
left, top = min(xs), min(ys)
box_bg = 0
light = 0
for y in range(top + 32, top + 65):
    for x in range(left + 74, left + 304):
        if x >= w or y >= h:
            continue
        r, g, b = pixels[x, y]
        if (r, g, b) == (104, 111, 130):
            box_bg += 1
        if r > 150 and g > 150 and b > 150:
            light += 1
if box_bg < 1000:
    print('TextField background missing (%d)' % box_bg, file=sys.stderr)
    sys.exit(1)
if light < 50:
    print('TextField text missing (%d)' % light, file=sys.stderr)
    sys.exit(1)
print('render: textfield bg=%d light=%d' % (box_bg, light))
PY

echo "== 2/3 edit + OK -> InfoStoreAdd =="
run_bg "$RUNTIME/ok.log" \
	NSCDE_POC_AUTOFOCUS=2 NSCDE_POC_AUTOTEXT=Typed \
	NSCDE_POC_AUTOCLICK=900 NSCDE_POC_AUTOCLICK_ID=4
sleep 3
kill "$CHILD" 2>/dev/null
wait "$CHILD" 2>/dev/null

grep -q "autotext: widget 2 title='SeedTyped' value=9" "$RUNTIME/ok.log" ||
	fail "typing failed"
grep -q 'Do -> InfoStoreAdd inputform.text "SeedTyped"' "$RUNTIME/ok.log" ||
	fail "GetTitle did not feed OK"
grep -q 'InfoStoreAdd inputform.text=SeedTyped' "$RUNTIME/ok.log" ||
	fail "compatd did not store inputform.text"
grep -q 'dispatch widget 4 signal 2' "$RUNTIME/ok.log" ||
	fail "OK case 2 (Quit) not reached"
grep -q 'no modules left' "$RUNTIME/ok.log" ||
	fail "OK did not quit the module"

echo "== 3/3 Dismiss -> CancelAction -> Quit =="
run_bg "$RUNTIME/dismiss.log" \
	NSCDE_POC_AUTOCLICK=900 NSCDE_POC_AUTOCLICK_ID=5
sleep 3
kill "$CHILD" 2>/dev/null
wait "$CHILD" 2>/dev/null

grep -q 'dispatch widget 5 signal -1' "$RUNTIME/dismiss.log" ||
	fail "Dismiss click not dispatched"
grep -q 'Do -> Nop' "$RUNTIME/dismiss.log" ||
	fail "CancelAction not executed"
grep -q 'SendSignal 5 2' "$RUNTIME/dismiss.log" ||
	fail "Dismiss did not send signal 2"
grep -q 'dispatch widget 5 signal 2' "$RUNTIME/dismiss.log" ||
	fail "Dismiss case 2 not dispatched"
grep -q 'Quit: exiting script' "$RUNTIME/dismiss.log" ||
	fail "Dismiss did not quit"
grep -q 'no modules left' "$RUNTIME/dismiss.log" ||
	fail "Dismiss did not terminate the module"

echo "RESULT: InputForm gate passed (render, TextField, OK/Dismiss, workaround chain)"
