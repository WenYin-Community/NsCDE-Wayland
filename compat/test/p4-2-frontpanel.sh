#!/bin/sh
#
# P4-2 acceptance: FrontPanel.actions + 20 Subpanels.
#
# FrontPanel is FvwmButtons (not FvwmScript): FrontPanel.actions defines
# 24 buttons, Subpanels.actions defines S1..S20 with ENTRY rows. nscde-paneld
# now parses both, renders the icon strip, opens subpanels (subsurface
# overlay above the panel) and executes entry commands.
#
# 1) real files: 24 buttons / 20 subpanels / 19 icons; autoclick Btn9 opens
#    S9 (12 entries); screenshot has colored button pixels and subpanel
#    text.
# 2) temp actions: Btn1 -> S1 -> entry "touch marker" proves the command
#    execution path.
#
# Usage: compat/test/p4-2-frontpanel.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p4-2-runtime}"
PANELD="$BUILD/panel/nscde-paneld"
FRONTPANEL="$ROOT/vendor/nscde/data/defaults/FrontPanel.actions"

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
[ -f "$FRONTPANEL" ] || fail "FrontPanel.actions missing"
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

echo "== real FrontPanel.actions =="
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
NSCDE_PANEL_AUTOEXIT_MS=2500 NSCDE_PANEL_AUTOCLICK_MS=800 \
NSCDE_PANEL_AUTOCLICK_BTN=9 \
"$PANELD" --vendor "$ROOT/vendor" --frontpanel "$FRONTPANEL" \
	>"$RUNTIME/real.log" 2>&1 &
PANELD_PID=$!
sleep 1.6
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/real.png" 2>/dev/null
SHOT_RC=$?
wait "$PANELD_PID"
PANELD_RC=$?
PANELD_PID=
[ "$SHOT_RC" = "0" ] || fail "grim real screenshot failed"
[ "$PANELD_RC" = "0" ] || fail "paneld (real) exited rc=$PANELD_RC"

grep -q 'frontpanel: 24 button(s), 20 subpanel(s)' "$RUNTIME/real.log" ||
	fail "real actions were not parsed as 24/20"
grep -q 'frontpanel: 19 icon(s) loaded of 24 button(s)' "$RUNTIME/real.log" ||
	fail "icon preload count changed (tail: $(tail -3 "$RUNTIME/real.log" | tr '\n' ' '))"
grep -q 'frontpanel: subpanel S9 .* (12 entries)' "$RUNTIME/real.log" ||
	fail "subpanel S9 was not opened with 12 entries"
sed 's/^/  /' "$RUNTIME/real.log" |
	grep -E 'frontpanel:|theme:'

python3 - "$RUNTIME/real.png" <<'PY' || fail "FrontPanel pixels wrong"
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
pixels = img.load()
w, h = img.size
top = h - 79
face = (153, 153, 153)
placeholder = (102, 102, 102)

colored = 0
for y in range(top + 20, min(top + 52, h)):
    for x in range(8, min(8 + 24 * 48, w)):
        r, g, b = pixels[x, y]
        if (r, g, b) not in (face, placeholder, (210, 210, 211),
                             (79, 79, 80)):
            colored += 1
if colored < 3000:
    print('button icons missing (colored=%d)' % colored, file=sys.stderr)
    sys.exit(1)

# Subpanel S9 opened at x=392, y=-318 from the panel top.
dark = 0
for y in range(max(0, top - 318), top):
    for x in range(392, min(598, w)):
        r, g, b = pixels[x, y]
        if r < 100 and g < 100 and b < 100:
            dark += 1
if dark < 200:
    print('subpanel text missing (dark=%d)' % dark, file=sys.stderr)
    sys.exit(1)
print('  button-colored=%d subpanel-dark=%d' % (colored, dark))
PY

echo "== entry command execution =="
MARKER="$RUNTIME/entry-marker"
cat >"$RUNTIME/front.actions" <<EOF
Btn1,__ICON1__,M1,FVWM,x
EOF
cat >"$RUNTIME/subs.actions" <<EOF
S1,NAME,Exec Test
S1,WIDTH,180
S1,ENABLED,1
S1,ENTRY,Run Marker,,NsCDE/Fphome.l.pm,touch $MARKER
EOF
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
NSCDE_PANEL_AUTOEXIT_MS=2000 NSCDE_PANEL_AUTOCLICK_MS=600 \
NSCDE_PANEL_AUTOCLICK_BTN=1 NSCDE_PANEL_AUTOCLICK_ENTRY=0 \
"$PANELD" --vendor "$ROOT/vendor" \
	--frontpanel "$RUNTIME/front.actions" \
	--subpanels "$RUNTIME/subs.actions" >"$RUNTIME/exec.log" 2>&1 &
PANELD_PID=$!
sleep 1.2
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/exec.png" 2>/dev/null
SHOT_RC=$?
wait "$PANELD_PID"
PANELD_RC=$?
PANELD_PID=
[ "$SHOT_RC" = "0" ] || fail "grim subpanel screenshot failed"
[ "$PANELD_RC" = "0" ] || fail "paneld (exec) exited rc=$PANELD_RC"
grep -q "frontpanel: exec: touch $MARKER" "$RUNTIME/exec.log" ||
	fail "entry command was not executed"
[ -f "$MARKER" ] || fail "entry command marker missing"
sed 's/^/  /' "$RUNTIME/exec.log" |
	grep -E 'frontpanel: (1 button|subpanel S1|entry|exec)'

python3 - "$RUNTIME/exec.png" <<'PY2' || fail "subpanel entry icon missing"
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
pixels = img.load()
w, h = img.size
top = h - 79
# Subpanel S1 sits above Btn1: x=8, height 56 (1 entry).
nonbg = 0
for y in range(max(0, top - 56), top):
    for x in range(8, min(188, w)):
        r, g, b = pixels[x, y]
        if (r, g, b) not in ((153, 153, 153), (210, 210, 211),
                             (79, 79, 80)):
            nonbg += 1
if nonbg < 100:
    print('subpanel pixels missing (%d)' % nonbg, file=sys.stderr)
    sys.exit(1)
print('  subpanel-nonbg=%d' % nonbg)
PY2

echo "RESULT: p4-2 acceptance passed (FrontPanel actions + 20 subpanels + exec)"
