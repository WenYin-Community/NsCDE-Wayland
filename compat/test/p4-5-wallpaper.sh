#!/bin/sh
#
# P4-5 acceptance: per-desk wallpaper.
#
# nscde-wallpaper is a background-layer client (wlr-layer-shell) that
# listens to ext-workspace-v1 and switches the image when the active
# workspace changes (--map N:PATH, or --dir DIR with deskN.png).
#
# The test creates red (desk 0) and blue (desk 2) images, captures the
# screen before and after wsprobe activates workspace 2 and checks the
# center pixel color plus the desk-switch logs.
#
# Usage: compat/test/p4-5-wallpaper.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p4-5-runtime}"
WALLPAPER="$BUILD/tools/nscde-wallpaper"
WSPROBE="$BUILD/tools/wsprobe"

fail() {
	printf 'FAIL: %s\n' "$*" >&2
	exit 1
}

cleanup() {
	[ -n "${WALLPAPER_PID:-}" ] && kill "$WALLPAPER_PID" 2>/dev/null
	[ -n "${LABWC_PID:-}" ] && kill "$LABWC_PID" 2>/dev/null
	rm -rf "$RUNTIME"
}

trap 'cleanup' EXIT INT TERM

[ -x "$WALLPAPER" ] || fail "nscde-wallpaper not built; run make compat"
[ -x "$WSPROBE" ] || fail "wsprobe not built; run make compat"
[ -d "$LABWC_CONF" ] || fail "labwc config missing; run make"
command -v python3 >/dev/null 2>&1 || fail "python3 (PIL) required"

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME"
chmod 700 "$RUNTIME"

python3 - "$RUNTIME" <<'PY' || fail "cannot create test images"
import sys
from PIL import Image

d = sys.argv[1]
Image.new('RGB', (1280, 720), (200, 30, 30)).save(d + '/red.png')
Image.new('RGB', (1280, 720), (30, 30, 200)).save(d + '/blue.png')
PY

# Use a private config dir with an empty autostart: the session autostart
# launches swaybg, which races the background layer under test.
mkdir -p "$RUNTIME/labwc"
cp "$LABWC_CONF/rc.xml" "$LABWC_CONF/menu.xml" \
	"$LABWC_CONF/environment" "$RUNTIME/labwc/"
printf '#!/bin/sh\n# no autostart for the wallpaper test\n' \
	>"$RUNTIME/labwc/autostart"
chmod 755 "$RUNTIME/labwc/autostart"

XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY= \
WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 \
labwc -C "$RUNTIME/labwc" >"$RUNTIME/labwc.log" 2>&1 &
LABWC_PID=$!

i=0
while [ ! -e "$RUNTIME/wayland-0" ]; do
	i=$((i + 1))
	[ "$i" -gt 100 ] && fail "labwc did not start"
	sleep 0.1
done

XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 10 "$WALLPAPER" --map 0:"$RUNTIME/red.png" \
	--map 2:"$RUNTIME/blue.png" --run-ms 5000 \
	>"$RUNTIME/wall.log" 2>&1 &
WALLPAPER_PID=$!

sleep 1.0
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/desk0.png" 2>/dev/null
SHOT_A=$?
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 5 "$WSPROBE" --activate 2 --wait-ms 800 \
	>"$RUNTIME/wsprobe.log" 2>&1
WSPROBE_RC=$?
[ "$WSPROBE_RC" = "0" ] || fail "wsprobe activate failed rc=$WSPROBE_RC"
sleep 1.0
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/desk2.png" 2>/dev/null
SHOT_B=$?
wait "$WALLPAPER_PID"
WALLPAPER_RC=$?
WALLPAPER_PID=
[ "$SHOT_A" = "0" ] && [ "$SHOT_B" = "0" ] || fail "screenshots failed"
[ "$WALLPAPER_RC" = "0" ] || fail "wallpaper exited rc=$WALLPAPER_RC"

echo "== wallpaper logs =="
grep -q 'configured 1280x720' "$RUNTIME/wall.log" ||
	fail "background surface was not configured"
grep -q "desk 0 -> $RUNTIME/red.png" "$RUNTIME/wall.log" ||
	fail "desk 0 image not applied"
grep -q "desk 2 -> $RUNTIME/blue.png" "$RUNTIME/wall.log" ||
	fail "desk 2 image not applied"
sed 's/^/  /' "$RUNTIME/wall.log"

echo "== screenshots =="
python3 - "$RUNTIME" <<'PY' || fail "wallpaper pixels wrong"
import sys
from PIL import Image

d = sys.argv[1]


def center(path):
    img = Image.open(path).convert('RGB')
    return img.getpixel((640, 300))


a = center(d + '/desk0.png')
b = center(d + '/desk2.png')
if not (a[0] > 150 and a[1] < 80 and a[2] < 80):
    print('desk0 is not red: %r' % (a,), file=sys.stderr)
    sys.exit(1)
if not (b[2] > 150 and b[0] < 80 and b[1] < 80):
    print('desk2 is not blue: %r' % (b,), file=sys.stderr)
    sys.exit(1)
print('  desk0-center=%r desk2-center=%r' % (a, b))
PY

echo "RESULT: p4-5 acceptance passed (per-desk wallpaper switches on workspace change)"
