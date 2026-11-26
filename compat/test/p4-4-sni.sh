#!/bin/sh
#
# P4-4 acceptance: SNI tray (StatusNotifierWatcher + Host).
#
# nscde-paneld --sni owns org.kde.StatusNotifierWatcher on the session
# bus, registers itself as host, mirrors item icons/titles and renders
# them at the right edge of the panel. A minimal item (sniitem) exports
# a red 16x16 IconPixmap and appends to a marker file when Activate is
# called; the headless hook clicks the tray item.
#
# The whole test runs inside dbus-run-session so the bus is private.
#
# Usage: compat/test/p4-4-sni.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p4-4-runtime}"
PANELD="$BUILD/panel/nscde-paneld"
SNIITEM="$BUILD/tools/sniitem"

if [ "${1:-}" != "--inner" ]; then
	command -v dbus-run-session >/dev/null 2>&1 ||
		{ echo "FAIL: dbus-run-session not available" >&2; exit 1; }
	exec dbus-run-session -- "$0" --inner
fi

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
[ -x "$SNIITEM" ] || fail "sniitem not built; run make compat"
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
NSCDE_PANEL_AUTOEXIT_MS=4000 NSCDE_PANEL_AUTOCLICK_TRAY=0 \
"$PANELD" --vendor "$ROOT/vendor" --sni >"$RUNTIME/paneld.log" 2>&1 &
PANELD_PID=$!

sleep 0.7
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 8 "$SNIITEM" --run-ms 2500 --marker "$RUNTIME/marker" \
	>"$RUNTIME/item.log" 2>&1 &
ITEM_PID=$!
sleep 1.2
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/shot.png" 2>/dev/null
SHOT_RC=$?
wait "$ITEM_PID"
ITEM_RC=$?
wait "$PANELD_PID"
PANELD_RC=$?
PANELD_PID=
[ "$SHOT_RC" = "0" ] || fail "grim screenshot failed"
[ "$ITEM_RC" = "0" ] || fail "sniitem exited rc=$ITEM_RC"
[ "$PANELD_RC" = "0" ] || fail "paneld exited rc=$PANELD_RC"

echo "== SNI logs =="
grep -q 'sni: watcher ready (org.kde.StatusNotifierWatcher)' \
	"$RUNTIME/paneld.log" || fail "watcher did not start"
grep -q "sni: item 'SNI Test Item' registered" "$RUNTIME/paneld.log" ||
	fail "item was not registered with the host"
grep -q '16x16 icon' "$RUNTIME/paneld.log" || fail "icon was not parsed"
grep -q "sni: activate 'SNI Test Item'" "$RUNTIME/paneld.log" ||
	fail "tray activation was not dispatched"
grep -q 'Activate called' "$RUNTIME/item.log" ||
	fail "item did not receive Activate"
[ -f "$RUNTIME/marker" ] || fail "Activate marker missing"
grep -q 'activated' "$RUNTIME/marker" || fail "marker content wrong"
sed 's/^/  /' "$RUNTIME/paneld.log" | grep -E 'sni:'
sed 's/^/  /' "$RUNTIME/item.log"

echo "== screenshot =="
python3 - "$RUNTIME/shot.png" <<'PY' || fail "tray pixels wrong"
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
pixels = img.load()
w, h = img.size
top = h - 79
red = 0
for y in range(top + 20, min(top + 60, h)):
    for x in range(max(0, w - 60), w):
        r, g, b = pixels[x, y]
        if r > 150 and g < 100 and b < 100:
            red += 1
if red < 100:
    print('tray icon pixels missing (red=%d)' % red, file=sys.stderr)
    sys.exit(1)
print('  tray-red=%d' % red)
PY

echo "RESULT: p4-4 acceptance passed (SNI watcher/host, icon render, Activate)"
