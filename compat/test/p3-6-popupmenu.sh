#!/bin/sh
#
# P3-6 acceptance: PopupMenu popup interaction.
#
# Clicking a PopupMenu widget opens an xdg_popup below it (positioner:
# anchor bottom-left, gravity bottom-right, slide/flip constraints),
# rendered with the widget colorset and the current value highlighted.
# Choosing a row updates the widget value, closes the popup and
# dispatches SingleClic.
#
# Headless flow: NSCDE_POC_AUTOPOPUP opens widget 3 after 600 ms and the
# runtime picks row 1 ("Beta") 400 ms later; a screenshot at 900 ms must
# show the highlighted popup row.
#
# Usage: compat/test/p3-6-popupmenu.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p3-6-runtime}"
SCRIPT="$HERE/p3-6-popupmenu.script"

fail() {
	printf 'FAIL: %s\n' "$*" >&2
	exit 1
}

cleanup() {
	[ -n "${LABWC_PID:-}" ] && kill "$LABWC_PID" 2>/dev/null
	pkill -f 'compat/build/libfvwmscript' 2>/dev/null
	rm -rf "$RUNTIME"
}

trap 'cleanup' EXIT INT TERM

[ -x "$BUILD/compatd/compatd" ] || fail "compatd not built; run make compat"
[ -f "$SCRIPT" ] || fail "test script missing"
[ -d "$LABWC_CONF" ] || fail "labwc config missing; run make"

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME/home/.NsCDE"
chmod 700 "$RUNTIME" "$RUNTIME/home"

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

HOME="$RUNTIME/home" XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
NSCDE_POC_AUTOPOPUP=600 NSCDE_POC_AUTOPOPUP_ID=3 \
NSCDE_POC_AUTOPOPUP_ROW=1 NSCDE_POC_AUTOEXIT_MS=1800 \
timeout 10 "$BUILD/compatd/compatd" \
	--vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$SCRIPT" >"$RUNTIME/run.log" 2>&1 &
COMPATD_PID=$!

sleep 0.9
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/shot.png" 2>/dev/null
SHOT_RC=$?
wait "$COMPATD_PID"
COMPATD_RC=$?
[ "$SHOT_RC" = "0" ] || fail "grim screenshot failed"
[ -s "$RUNTIME/shot.png" ] || fail "screenshot missing"
[ "$COMPATD_RC" = "0" ] || fail "compatd run exited rc=$COMPATD_RC"

echo "== popup logs =="
grep -q 'popup: opened widget 3 below 20,70 size' "$RUNTIME/run.log" ||
	fail "popup did not open below widget 3"
grep -q 'popup: configured 200x' "$RUNTIME/run.log" ||
	fail "popup xdg_surface was not configured"
grep -q 'popup: widget 3 selected row 1' "$RUNTIME/run.log" ||
	fail "popup row 1 was not selected"
grep -q "ChangeTitle 2 = '1'" "$RUNTIME/run.log" ||
	fail "PopupMenu value did not reach the script"
grep -q 'syntax error\|fvwm parser failed' "$RUNTIME/run.log" &&
	fail "test script did not use the generated parser"
sed 's/^/  /' "$RUNTIME/run.log" |
	grep -E 'popup:|ChangeTitle|autotrigger'

echo "== screenshot =="
python3 - "$RUNTIME/shot.png" <<'PY' || fail "popup pixels wrong"
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
pixels = img.load()
w, h = img.size
bg = (73, 146, 167)      # colorset 22 background
hilite = (173, 206, 215)  # colorset 22 hilite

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

# Popup area: below widget 3 (20,40 size 200x30) in window coordinates.
x0, y0 = left + 20, top + 70
x1, y1 = min(left + 220, w), min(top + 145, h)
count = 0
for y in range(y0, y1):
    for x in range(x0, x1):
        if pixels[x, y] == hilite:
            count += 1
if count < 500:
    print('popup highlight row missing (hilite=%d)' % count,
          file=sys.stderr)
    sys.exit(1)
print('  window=%dx%d popup-hilite=%d' %
      (max(xs) - left + 1, max(ys) - top + 1, count))
PY

echo "RESULT: p3-6 acceptance passed (xdg_popup open/hover/select)"
