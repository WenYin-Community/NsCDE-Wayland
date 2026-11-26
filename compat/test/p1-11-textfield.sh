#!/bin/sh
#
# P1-11 acceptance: TextField control and value semantics.
#   - rendering: sunken input box with "Seed" (colorset 20) and a caret
#   - ChangeValue 2 228 clamps to the text length (value=4)
#   - typing + OK: GetTitle feeds InfoStoreAdd inputform.text "SeedTyped"
#   - GetValue/GetTitle synthetic script reports 2 / "abc"
#
# Usage: compat/test/p1-11-textfield.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-11-runtime}"
INPUTFORM="$ROOT/vendor/nscde/lib/scripts/InputForm"
GETVALUE_SCRIPT="$HERE/p1-11-getvalue.script"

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
[ -f "$INPUTFORM" ] || fail "InputForm not vendored"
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

echo "== rendering + ChangeValue =="
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 NSCDE_WLV_DUMP=1 \
	"$BUILD/compatd/compatd" --vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" --script "$INPUTFORM" \
	--args "Prompt Seed InputDemo stdalone Nop Nop" \
	>"$RUNTIME/render.log" 2>&1 &
CP=$!
sleep 2
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/shot.png" 2>/dev/null
kill "$CP" 2>/dev/null
wait "$CP" 2>/dev/null

grep -q 'ChangeValue 2 = 4' "$RUNTIME/render.log" ||
	fail "ChangeValue not applied/clamped"
grep -q 'after-init widget 2 .* size=230x33 .* colorset=20 value=4' \
	"$RUNTIME/render.log" || fail "TextField dump mismatch"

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
# TextField: Position 74,32 Size 230x33 relative to window content.
box_bg = 0
light_text = 0
for y in range(top + 32, top + 65):
    for x in range(left + 74, left + 304):
        if x >= w or y >= h:
            continue
        r, g, b = pixels[x, y]
        if (r, g, b) == (104, 111, 130):
            box_bg += 1
        if r > 150 and g > 150 and b > 150:
            light_text += 1
if box_bg < 1000:
    print('TextField background missing (box_bg=%d)' % box_bg,
          file=sys.stderr)
    sys.exit(1)
if light_text < 50:
    print('TextField text missing (light=%d)' % light_text,
          file=sys.stderr)
    sys.exit(1)
print('textfield pixels: bg=%d light=%d' % (box_bg, light_text))
PY

echo "== typing + OK -> GetTitle -> InfoStoreAdd =="
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
NSCDE_POC_AUTOFOCUS=2 NSCDE_POC_AUTOTEXT=Typed \
NSCDE_POC_AUTOCLICK=900 NSCDE_POC_AUTOCLICK_ID=4 \
timeout 6 "$BUILD/compatd/compatd" --vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" --script "$INPUTFORM" \
	--args "Prompt Seed InputDemo stdalone Nop Nop" \
	>"$RUNTIME/type.log" 2>&1

grep -q "autotext: widget 2 title='SeedTyped' value=9" "$RUNTIME/type.log" ||
	fail "text insertion failed"
grep -q 'Do -> InfoStoreAdd inputform.text "SeedTyped"' "$RUNTIME/type.log" ||
	fail "GetTitle did not feed the OK command"
grep -q 'InfoStoreAdd inputform.text=SeedTyped' "$RUNTIME/type.log" ||
	fail "compatd did not store the typed text"
grep -q 'no modules left' "$RUNTIME/type.log" ||
	fail "OK did not quit the module"

echo "== GetValue/GetTitle synthetic =="
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
timeout 4 "$BUILD/compatd/compatd" --vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$GETVALUE_SCRIPT" >"$RUNTIME/getvalue.log" 2>&1

grep -q 'InfoStoreAdd p1_11.value=2' "$RUNTIME/getvalue.log" ||
	fail "GetValue did not return 2"
grep -q 'InfoStoreAdd p1_11.title=abc' "$RUNTIME/getvalue.log" ||
	fail "GetTitle did not return abc"

echo "RESULT: p1-11 acceptance passed (TextField render/edit, ChangeValue, GetTitle/GetValue)"
