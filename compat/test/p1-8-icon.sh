#!/bin/sh
#
# P1-8 acceptance: widget icons render.
#   - ActionForm Widget 3 must draw NsCDE/Question.xpm (20x22)
#   - verified twice: gdk-pixbuf loader, and the built-in XPM fallback
#     (NSCDE_WL_XPM_FALLBACK=1)
#   - screenshot pixel check: the widget-3 area contains black icon pixels
#
# Usage: compat/test/p1-8-icon.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-8-runtime}"
ACTIONFORM="$ROOT/vendor/nscde/lib/scripts/ActionForm"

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

check_icon_pixels() {
	python3 - "$1" <<'PY' || exit 1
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
# Widget 3: Position 16,20 Size 32x32 relative to window content.
dark = 0
for y in range(top + 20, top + 52):
    for x in range(left + 16, left + 48):
        if x >= w or y >= h:
            continue
        r, g, b = pixels[x, y]
        if r < 30 and g < 30 and b < 30:
            dark += 1
if dark < 30:
    print('icon pixels missing (dark=%d)' % dark, file=sys.stderr)
    sys.exit(1)
print('icon pixels: %d' % dark)
PY
}

run_case() {
	# $1 = log file, $2 = screenshot, $3 = extra env (NAME=1)
	rm -f "$2"
	env $3 XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
		"$BUILD/compatd/compatd" \
		--vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$ACTIONFORM" \
		--args "Proceed OK Cancel Demo Nop Nop" >"$1" 2>&1 &
	CPID=$!
	sleep 2
	XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
		timeout 3 grim -o HEADLESS-1 "$2" 2>/dev/null
	kill "$CPID" 2>/dev/null
	wait "$CPID" 2>/dev/null
	[ -s "$2" ] || fail "screenshot missing ($2)"
}

echo "== gdk-pixbuf loader =="
run_case "$RUNTIME/run1.log" "$RUNTIME/shot1.png" "NSCDE_ICON_CASE=1"
grep -q "icon: loaded 'NsCDE/Question.xpm' 20x22" "$RUNTIME/run1.log" ||
	fail "icon not loaded (gdk-pixbuf path)"
grep -q 'xpm fallback' "$RUNTIME/run1.log" &&
	fail "unexpected fallback in gdk-pixbuf case"
check_icon_pixels "$RUNTIME/shot1.png" || fail "icon pixels missing (gdk-pixbuf)"

echo "== XPM fallback parser =="
run_case "$RUNTIME/run2.log" "$RUNTIME/shot2.png" "NSCDE_WL_XPM_FALLBACK=1"
grep -q "icon: loaded 'NsCDE/Question.xpm' 20x22 (xpm fallback)" \
	"$RUNTIME/run2.log" || fail "icon not loaded via XPM fallback"
check_icon_pixels "$RUNTIME/shot2.png" || fail "icon pixels missing (fallback)"

echo "RESULT: p1-8 acceptance passed (icon rendered via gdk-pixbuf and XPM fallback)"
