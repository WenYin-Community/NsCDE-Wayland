#!/bin/sh
#
# P4-3 acceptance: wlr-foreign-toplevel -> module window list.
#
# compatd binds zwlr_foreign_toplevel_manager_v1, tracks titles/app_ids
# and forwards "ToplevelList <count> <titles>" to modules via M_STRING
# (available to scripts as LastString). The test starts a FvwmScript
# module window, then wlwindow creates a second toplevel and exits.
# Logs must show 1 -> 2 -> 1 windows and the module must receive both
# snapshots.
#
# Usage: compat/test/p4-3-toplevel.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p4-3-runtime}"
SCRIPT="$HERE/p4-3-toplevel.script"
WLWINDOW="$BUILD/tools/wlwindow"

fail() {
	printf 'FAIL: %s\n' "$*" >&2
	exit 1
}

cleanup() {
	[ -n "${COMPATD_PID:-}" ] && kill "$COMPATD_PID" 2>/dev/null
	[ -n "${LABWC_PID:-}" ] && kill "$LABWC_PID" 2>/dev/null
	pkill -f 'compat/build/libfvwmscript' 2>/dev/null
	rm -rf "$RUNTIME"
}

trap 'cleanup' EXIT INT TERM

[ -x "$BUILD/compatd/compatd" ] || fail "compatd not built; run make compat"
[ -x "$WLWINDOW" ] || fail "wlwindow not built; run make compat"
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
NSCDE_POC_AUTOEXIT_MS=4500 \
timeout 12 "$BUILD/compatd/compatd" \
	--vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$SCRIPT" >"$RUNTIME/run.log" 2>&1 &
COMPATD_PID=$!

sleep 1.0
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 5 "$WLWINDOW" --title "P4 Test Window" --run-ms 1500 \
	>"$RUNTIME/wlwindow.log" 2>&1
WLWINDOW_RC=$?
[ "$WLWINDOW_RC" = "0" ] || fail "wlwindow exited rc=$WLWINDOW_RC"
sleep 2.0
wait "$COMPATD_PID"
COMPATD_RC=$?
COMPATD_PID=
[ "$COMPATD_RC" = "0" ] || fail "compatd exited rc=$COMPATD_RC"

echo "== toplevel logs =="
grep -q 'toplevel: wlr-foreign-toplevel bridge active' "$RUNTIME/run.log" ||
	fail "toplevel bridge did not initialise"
grep -q 'toplevel: 1 window(s): 1|Toplevel Bridge Test' "$RUNTIME/run.log" ||
	fail "module window was not tracked"
grep -q 'toplevel: 2 window(s): 2|Toplevel Bridge Test|P4 Test Window' \
	"$RUNTIME/run.log" || fail "wlwindow was not tracked"
grep -q 'toplevel list: 2|Toplevel Bridge Test|P4 Test Window' \
	"$RUNTIME/run.log" || fail "module did not receive the 2-window list"
back=$(grep -c 'toplevel: 1 window(s)' "$RUNTIME/run.log")
[ "$back" -ge 2 ] || fail "window list did not shrink back to 1 (got $back)"
sed 's/^/  /' "$RUNTIME/run.log" | grep -E 'toplevel:|toplevel list:'

echo "RESULT: p4-3 acceptance passed (foreign-toplevel list tracked and pushed)"
