#!/bin/sh
#
# P3-1 acceptance: FrontPanel host with in-process wl_subsurface applet.
#
# Cross-client window embedding does not exist in Wayland; the C1 design
# from docs/fvwmscript-compat-evaluation.md embeds applets as subsurfaces
# of the panel's own layer-shell surface. This test runs nscde-paneld on
# headless labwc and checks:
#   - the layer surface is configured and the applet is parsed with the
#     vendored fvwm3 grammar (3 widgets)
#   - the applet is embedded as a wl_subsurface at 24,8 size 120x48
#   - screenshot: bottom 79 px strip is CDE face colour 0x999999 with the
#     top highlight line, and the applet area contains dark text pixels
#     (before the parent-surface commit fix it was entirely background)
#
# Usage: compat/test/p3-1-panel.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p3-1-runtime}"
PANELD="$BUILD/panel/nscde-paneld"
APPLET="$ROOT/compat/panel/applet-demo.script"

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
[ -f "$APPLET" ] || fail "applet demo script missing"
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
NSCDE_PANEL_AUTOEXIT_MS=1400 \
"$PANELD" --applet "$APPLET" >"$RUNTIME/paneld.log" 2>&1 &
PANELD_PID=$!

sleep 0.9
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/shot.png" 2>/dev/null
SHOT_RC=$?
wait "$PANELD_PID"
PANELD_RC=$?
PANELD_PID=

[ "$SHOT_RC" = "0" ] || fail "grim screenshot failed"
[ -s "$RUNTIME/shot.png" ] || fail "screenshot missing"
[ "$PANELD_RC" = "0" ] || fail "nscde-paneld exited rc=$PANELD_RC"

echo "== paneld log =="
grep -q "applet: parsed 'Demo Applet' 120x48, 3 widget(s)" \
	"$RUNTIME/paneld.log" || fail "applet not parsed (log: $(tr '\n' ' ' <"$RUNTIME/paneld.log"))"
grep -q 'panel: configured ' "$RUNTIME/paneld.log" ||
	fail "layer surface never configured"
grep -q 'applet: embedded via wl_subsurface at 24,8 size 120x48' \
	"$RUNTIME/paneld.log" || fail "applet subsurface not embedded"
grep -q 'autoexit after ' "$RUNTIME/paneld.log" ||
	fail "paneld did not autoexit cleanly"
sed 's/^/  /' "$RUNTIME/paneld.log"

echo "== screenshot =="
python3 - "$RUNTIME/shot.png" <<'PY' || fail "panel pixels wrong"
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
pixels = img.load()
w, h = img.size
top = h - 79
if top < 0:
    print('screen too short for a 79 px panel', file=sys.stderr)
    sys.exit(1)

face = 0
hilite = 0
shadow = 0
for y in range(top, h):
    for x in range(w):
        r, g, b = pixels[x, y]
        if (r, g, b) == (153, 153, 153):
            face += 1
        elif (r, g, b) == (210, 210, 211):
            hilite += 1
        elif (r, g, b) == (79, 79, 80):
            shadow += 1

# 1280x79 strip: face dominates, 2 px highlight top, 2 px shadow bottom.
if face < w * 60:
    print('panel face pixels missing (face=%d)' % face, file=sys.stderr)
    sys.exit(1)
if hilite < w * 1:
    print('panel highlight line missing (hilite=%d)' % hilite,
          file=sys.stderr)
    sys.exit(1)
if shadow < w * 1:
    print('panel shadow line missing (shadow=%d)' % shadow,
          file=sys.stderr)
    sys.exit(1)

# Applet subsurface at 24,8 size 120x48: glyph pixels must be visible.
# The runtime uses the real Colorset.fvwmconf, so the text is white on the
# colorset 22 background (the previous hand-drawn demo used black).
dark = 0
light = 0
for y in range(top + 8, min(top + 48, h)):
    for x in range(24, 144):
        if x >= w:
            continue
        r, g, b = pixels[x, y]
        if r < 80 and g < 80 and b < 80:
            dark += 1
        elif r > 200 and g > 200 and b > 200:
            light += 1
if dark + light < 30:
    print('applet text pixels missing (dark=%d light=%d)' %
          (dark, light), file=sys.stderr)
    sys.exit(1)

print('  face=%d hilite=%d shadow=%d applet-text=%d' %
      (face, hilite, shadow, dark + light))
PY

echo "RESULT: p3-1 acceptance passed (panel layer surface + wl_subsurface applet)"
