#!/bin/sh
#
# Phase 0 acceptance harness.
#
# Verifies, against a throw-away headless labwc session:
#   1. ext-workspace exposes one handle per configured desktop (4) and
#      activate requests produce state events (the R16 re-test);
#   2. compatd spawns fvwmscript-wl with the fvwm module handshake, the
#      module receives the config dump, renders a window, and a Do{}
#      command comes back and is executed.
#
# Usage: compat/test/phase0.sh [--keep]
# Requires: labwc (>= 0.20), built compat/ tree (meson).
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-poc-runtime}"
MARKER=/tmp/nscde-poc-click.log
KEEP=0
[ "${1:-}" = "--keep" ] && KEEP=1

fail() {
	printf 'FAIL: %s\n' "$*" >&2
	cleanup
	exit 1
}

cleanup() {
	[ -n "${COMPATD_PID:-}" ] && kill "$COMPATD_PID" 2>/dev/null
	[ -n "${LABWC_PID:-}" ] && kill "$LABWC_PID" 2>/dev/null
	wait 2>/dev/null
	if [ "$KEEP" -eq 0 ]; then
		rm -rf "$RUNTIME"
	fi
}

trap 'cleanup' EXIT INT TERM

[ -x "$BUILD/compatd/compatd" ] || fail "compatd not built ($BUILD/compatd/compatd)"
[ -x "$BUILD/libfvwmscript/fvwmscript-wl" ] ||
	fail "fvwmscript-wl not built"
[ -x "$BUILD/tools/wsprobe" ] || fail "wsprobe not built"
[ -d "$LABWC_CONF" ] || fail "labwc config not generated ($LABWC_CONF); run make"

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME"
chmod 700 "$RUNTIME"
rm -f "$MARKER"

echo "== starting headless labwc =="
XDG_RUNTIME_DIR="$RUNTIME" \
WAYLAND_DISPLAY= \
WLR_BACKENDS=headless \
WLR_LIBINPUT_NO_DEVICES=1 \
labwc -C "$LABWC_CONF" >"$RUNTIME/labwc.log" 2>&1 &
LABWC_PID=$!

# Wait for the Wayland socket (up to 10 s).
i=0
while [ ! -e "$RUNTIME/wayland-0" ]; do
	i=$((i + 1))
	[ "$i" -gt 100 ] && fail "labwc did not create wayland-0 (see $RUNTIME/labwc.log)"
	sleep 0.1
done
echo "labwc up (pid $LABWC_PID)"

export XDG_RUNTIME_DIR="$RUNTIME"
export WAYLAND_DISPLAY=wayland-0

echo
echo "== wsprobe: initial state =="
WS_OUT=$("$BUILD/tools/wsprobe" --wait-ms 3000) || fail "wsprobe initial state failed"
printf '%s\n' "$WS_OUT"
COUNT=$(printf '%s\n' "$WS_OUT" | sed -n 's/^workspaces: //p')
[ -n "$COUNT" ] || fail "wsprobe: no workspace count"
[ "$COUNT" -ge 4 ] || fail "wsprobe: expected >= 4 workspaces, got $COUNT"

echo
echo "== wsprobe: activate workspace 1 =="
ACT_OUT=$("$BUILD/tools/wsprobe" --activate 1 --wait-ms 3000) ||
	fail "wsprobe activate failed"
printf '%s\n' "$ACT_OUT"
printf '%s\n' "$ACT_OUT" | grep -q 'active_index: 1' ||
	fail "workspace 1 did not become active (R16 re-test failed)"

echo
echo "== compatd + fvwmscript-wl: end-to-end Do{} =="
NSCDE_POC_AUTOCLICK=900 \
"$BUILD/compatd/compatd" \
	--vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$HERE/poc.script" >"$RUNTIME/compatd.log" 2>&1 &
COMPATD_PID=$!

i=0
while [ ! -s "$MARKER" ]; do
	i=$((i + 1))
	[ "$i" -gt 200 ] && {
		sed -n '1,80p' "$RUNTIME/compatd.log"
		fail "marker $MARKER not written (see $RUNTIME/compatd.log)"
	}
	sleep 0.1
done
echo "marker written: $(cat "$MARKER")"

# The module must have completed the startup handshake.
grep -q "finished startup" "$RUNTIME/compatd.log" ||
	fail "module did not complete the startup handshake"
grep -q "exec: sh -c" "$RUNTIME/compatd.log" ||
	fail "compatd did not execute the Do{} command"
grep -q "requests config (match '\*FvwmScript')" "$RUNTIME/compatd.log" ||
	fail "module did not request *FvwmScript config"

echo
echo "RESULT: phase 0 all checks passed"
