#!/bin/sh
#
# P3-2 acceptance: real applets in the FrontPanel host.
#
# nscde-paneld links libfvwmscript-core (the shared runtime extracted from
# fvwmscript-wl) and loads three unmodified NsCDE applets in-process:
#   - MonthDayApplet: Init runs `getfont` and `date`, PeriodicTasks runs
#     once per second (fvwm3 semantics)
#   - FpLite: Init + PeriodicTasks (load average helper)
#   - WSM: needs script arguments ("4 2 2"); renders 25 widgets and must
#     not Quit during Init
# Checks: theme colorsets from Colorset.fvwmconf, parsed/init/periodic
# logs, three embedded subsurfaces, and screenshot pixels per applet.
#
# Usage: compat/test/p3-2-applets.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p3-2-runtime}"
PANELD="$BUILD/panel/nscde-paneld"
SCRIPTS="$ROOT/vendor/nscde/lib/scripts"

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
[ -f "$SCRIPTS/MonthDayApplet" ] || fail "vendored scripts missing"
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
NSCDE_PANEL_AUTOEXIT_MS=3500 \
"$PANELD" --vendor "$ROOT/vendor" \
	--applet "$SCRIPTS/MonthDayApplet" --applet-x 8 --applet-y 8 \
	--applet "$SCRIPTS/FpLite" --applet-x 72 --applet-y 12 \
	--applet "$SCRIPTS/WSM" --applet-x 120 --applet-y 4 \
		--applet-args "4 2 2" \
	>"$RUNTIME/paneld.log" 2>&1 &
PANELD_PID=$!

sleep 2.5
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/shot.png" 2>/dev/null
SHOT_RC=$?
wait "$PANELD_PID"
PANELD_RC=$?
PANELD_PID=

[ "$SHOT_RC" = "0" ] || fail "grim screenshot failed"
[ -s "$RUNTIME/shot.png" ] || fail "screenshot missing"
[ "$PANELD_RC" = "0" ] || fail "nscde-paneld exited rc=$PANELD_RC"

echo "== runtime logs =="
grep -q 'theme: [1-9][0-9]* colorset(s)' "$RUNTIME/paneld.log" ||
	fail "Colorset.fvwmconf not loaded"
grep -q "applet: parsed 'FPMonthDayApplet' 56x56" "$RUNTIME/paneld.log" ||
	fail "MonthDayApplet not parsed"
grep -q "applet: parsed 'FpLite' 36x34" "$RUNTIME/paneld.log" ||
	fail "FpLite not parsed"
grep -q "applet: parsed 'WSM' 260x70" "$RUNTIME/paneld.log" ||
	fail "WSM not parsed"
grep -q "init: Set \$MainFont = 'xft:" "$RUNTIME/paneld.log" ||
	fail "MonthDayApplet getfont failed"
grep -q "init: Set \$month = '[^']" "$RUNTIME/paneld.log" ||
	fail "MonthDayApplet date helper failed"
grep -q "applet: init done 'FPMonthDayApplet'" "$RUNTIME/paneld.log" ||
	fail "MonthDayApplet Init did not finish"
grep -q "applet: init done 'FpLite'" "$RUNTIME/paneld.log" ||
	fail "FpLite Init did not finish"
grep -q "applet: init done 'WSM'" "$RUNTIME/paneld.log" ||
	fail "WSM Init did not finish"
grep -q 'applet: embedded via wl_subsurface at 8,8 size 56x56' \
	"$RUNTIME/paneld.log" || fail "MonthDayApplet not embedded"
grep -q 'applet: embedded via wl_subsurface at 72,12 size 36x34' \
	"$RUNTIME/paneld.log" || fail "FpLite not embedded"
grep -q 'applet: embedded via wl_subsurface at 120,4 size 260x70' \
	"$RUNTIME/paneld.log" || fail "WSM not embedded"
for name in FPMonthDayApplet FpLite; do
	count=$(grep -c "applet '$name': periodic task executed" \
		"$RUNTIME/paneld.log")
	[ "$count" -ge 1 ] || fail "$name PeriodicTasks did not run"
done
grep -q 'autoexit after ' "$RUNTIME/paneld.log" ||
	fail "paneld did not autoexit cleanly"
grep -q 'unsupported function' "$RUNTIME/paneld.log" &&
	fail "applet used an unimplemented function"
sed 's/^/  /' "$RUNTIME/paneld.log" | grep -E \
	'theme:|applet: parsed|init: (Set \$MainFont|Set \$month|done)|periodic|embedded|autoexit'

echo "== screenshot =="
python3 - "$RUNTIME/shot.png" <<'PY' || fail "applet pixels wrong"
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
pixels = img.load()
w, h = img.size
top = h - 79
if top < 0:
    print('screen too short for a 79 px panel', file=sys.stderr)
    sys.exit(1)

panel_colors = {(153, 153, 153), (210, 210, 211), (79, 79, 80)}


def region(x0, y0, x1, y1):
    non = 0
    yellow = 0
    button = 0
    for y in range(top + y0, min(top + y1, h)):
        for x in range(x0, min(x1, w)):
            r, g, b = pixels[x, y]
            if (r, g, b) not in panel_colors:
                non += 1
            if r > 200 and g > 200 and b < 100:
                yellow += 1
            if 200 < r < 240 and 170 < g < 200 and 140 < b < 175:
                button += 1
    return non, yellow, button


monthday = region(8, 8, 64, 64)
fplite = region(72, 12, 108, 46)
wsm = region(120, 4, 380, 74)

if monthday[0] < 500:
    print('MonthDayApplet pixels missing (%d)' % monthday[0],
          file=sys.stderr)
    sys.exit(1)
if fplite[1] < 20:
    print('FpLite icon pixels missing (yellow=%d)' % fplite[1],
          file=sys.stderr)
    sys.exit(1)
if wsm[2] < 100:
    print('WSM buttons missing (button=%d)' % wsm[2], file=sys.stderr)
    sys.exit(1)

print('  monthday-nonbg=%d fplite-yellow=%d wsm-button=%d' %
      (monthday[0], fplite[1], wsm[2]))
PY

echo "RESULT: p3-2 acceptance passed (3 real applets: Init + PeriodicTasks + render)"
