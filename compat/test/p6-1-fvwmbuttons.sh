#!/bin/sh
#
# P6-1 acceptance: FrontPanel rendered by the ported fvwm3 FvwmButtons
# layout engine (parse.c/button.c/misc.c + SetButtonSize), not by a
# hand-written layout.
#
# nscde-paneld --fvwmconf loads FrontPanel.fvwm3.fvwmconf through the
# compatd config engine (Test/PipeRead/InfoStore executed) and builds the
# original button tree: root 1015x79 centered, menu/handle 21px, left 5
# launchers (63px), WSM area 343px, right 5 launchers, right handle.
# Applets are placed into their original slots (MonthDay -> Btn2,
# FpLite -> FpLite).
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p6-1-runtime}"
PANELD="$BUILD/panel/nscde-paneld"
FVWMCONF="$ROOT/vendor/nscde/data/fvwm/FrontPanel.fvwm3.fvwmconf"
ACTIONS="$ROOT/vendor/nscde/data/defaults/FrontPanel.actions"

fail() {
	printf 'FAIL: %s\n' "$*" >&2
	exit 1
}

cleanup() {
	[ -n "${PANELD_PID:-}" ] && kill "$PANELD_PID" 2>/dev/null
	[ -n "${LABWC_PID:-}" ] && kill "$LABWC_PID" 2>/dev/null
	rm -rf "$RUNTIME"
}

trap 'cleanup' EXIT INT TERM

[ -x "$PANELD" ] || fail "nscde-paneld not built; run make compat"
[ -f "$FVWMCONF" ] || fail "FrontPanel.fvwm3.fvwmconf missing"
[ -f "$ACTIONS" ] || fail "FrontPanel.actions missing"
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

XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
NSCDE_PANEL_AUTOEXIT_MS=1500 \
"$PANELD" --vendor "$ROOT/vendor" --fvwmconf "$FVWMCONF" \
	--frontpanel "$ACTIONS" \
	--applet "$ROOT/vendor/nscde/lib/scripts/MonthDayApplet" \
	--applet "$ROOT/vendor/nscde/lib/scripts/FpLite" \
	>"$RUNTIME/run.log" 2>&1 &
PANELD_PID=$!
sleep 1.1
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/shot.png" 2>/dev/null
SHOT_RC=$?
wait "$PANELD_PID"
PANELD_RC=$?
PANELD_PID=
[ "$SHOT_RC" = "0" ] || fail "grim screenshot failed"
[ "$PANELD_RC" = "0" ] || fail "paneld exited rc=$PANELD_RC"

echo "== FvwmButtons layout =="
grep -q 'fvwmbuttons: 1015x79, 8 top-level node(s)' "$RUNTIME/run.log" ||
	fail "original layout tree not built (tail: $(tail -4 "$RUNTIME/run.log" | tr '\n' ' '))"
grep -q "fvwmbuttons: applet 'MonthDayApplet' in Btn2" "$RUNTIME/run.log" ||
	fail "MonthDayApplet not placed in Btn2"
grep -q "fvwmbuttons: applet 'FpLite' in FpLite" "$RUNTIME/run.log" ||
	fail "FpLite not placed in its WSM-area slot"
grep -q 'applet: embedded via wl_subsurface' "$RUNTIME/run.log" ||
	fail "applet subsurface missing"
grep -q 'pclock: Btn1 clock at' "$RUNTIME/run.log" ||
	fail "pclock was not placed in the empty Btn1 swallow slot"
grep -E 'fvwmbuttons:|embedded|pclock:' "$RUNTIME/run.log" | sed 's/^/  /'

echo "== screenshot =="
python3 - "$RUNTIME/shot.png" <<'PY' || fail "layout pixels wrong"
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
px = img.load()
w, h = img.size
top = h - 79
face = (153, 153, 153)
button_bg = (198, 178, 168)  # colorset 23
inset = 0
outside = 0
launcher = 0
for y in range(top, h):
    for x in range(w):
        c = px[x, y]
        if c == face or c == button_bg:
            if 132 <= x < 1147:
                inset += 1
            elif c == face:
                outside += 1
# Btn3 icon area: content x0=132 + 147 .. 209
for y in range(top + 17, top + 77):
    for x in range(132 + 147, 132 + 209):
        r, g, b = px[x, y]
        if (r, g, b) != face and (r, g, b) != button_bg:
            launcher += 1
# Btn1 (pclock) must not stay black: the empty swallow slot used to
# paint pressColorset 24 (a pixmap colorset with no bg colour).
black = 0
for y in range(top + 17, top + 77):
    for x in range(132 + 22, 132 + 84):
        r, g, b = px[x, y]
        if r < 20 and g < 20 and b < 20:
            black += 1
if black > 300:
    print('Btn1 clock slot is black (%d)' % black, file=sys.stderr)
    sys.exit(1)
if inset < 1015 * 50:
    print('panel content background missing (%d)' % inset, file=sys.stderr)
    sys.exit(1)
if outside > 200:
    print('panel is not centered: %d face pixels outside content'
          % outside, file=sys.stderr)
    sys.exit(1)
if launcher < 500:
    print('launcher icon pixels missing (%d)' % launcher, file=sys.stderr)
    sys.exit(1)
print('  content-face=%d outside-face=%d launcher-icon=%d'
      % (inset, outside, launcher))
PY

echo "RESULT: p6-1 acceptance passed (original FvwmButtons layout)"
