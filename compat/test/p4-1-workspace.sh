#!/bin/sh
#
# P4-1 acceptance: ext-workspace -> M_NEW_DESK event bridge.
#
# compatd connects to the compositor as a Wayland client, binds
# ext_workspace_manager_v1 and maps the active workspace to the fvwm
# desk number (0-based). On change it updates $[desk.n]/$[page.*] in the
# config store and broadcasts M_NEW_DESK to every module.
#
# Flow: a test module reports $[desk.n] through InfoStoreAdd once per
# second; wsprobe activates workspace index 2 mid-run. Logs must show
# desk 0 -> 2, the module must receive the desktop-change packet and the
# next periodic tick must expand $[desk.n] to 2.
#
# Usage: compat/test/p4-1-workspace.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p4-1-runtime}"
SCRIPT="$HERE/p4-1-workspace.script"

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
[ -x "$BUILD/tools/wsprobe" ] || fail "wsprobe not built; run make compat"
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
NSCDE_POC_AUTOEXIT_MS=5000 \
timeout 12 "$BUILD/compatd/compatd" \
	--vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$SCRIPT" >"$RUNTIME/run.log" 2>&1 &
COMPATD_PID=$!

sleep 1.5
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 5 "$BUILD/tools/wsprobe" --activate 2 --wait-ms 800 \
	>"$RUNTIME/wsprobe.log" 2>&1
WSPROBE_RC=$?
[ "$WSPROBE_RC" = "0" ] || fail "wsprobe activate failed rc=$WSPROBE_RC"
sleep 2.0
wait "$COMPATD_PID"
COMPATD_RC=$?
COMPATD_PID=
[ "$COMPATD_RC" = "0" ] || fail "compatd exited rc=$COMPATD_RC"

echo "== bridge logs =="
grep -q 'workspace: active desk 0 of 4' "$RUNTIME/run.log" ||
	fail "initial desk was not reported"
grep -q 'workspace: ext-workspace bridge active' "$RUNTIME/run.log" ||
	fail "bridge did not initialise"
grep -q 'InfoStoreAdd p4.desk=0' "$RUNTIME/run.log" ||
	fail "initial \$[desk.n] did not expand to 0"
grep -q 'workspace: active desk 2 of 4' "$RUNTIME/run.log" ||
	fail "workspace activation was not observed"
grep -q 'desktop change packet' "$RUNTIME/run.log" ||
	fail "M_NEW_DESK was not delivered to the module"
grep -q 'InfoStoreAdd p4.desk=2' "$RUNTIME/run.log" ||
	fail "\$[desk.n] did not expand to 2 after activation"
sed 's/^/  /' "$RUNTIME/run.log" |
	grep -E 'workspace:|InfoStoreAdd p4|desktop change'
echo "== wsprobe =="
grep -q 'active_index: 2' "$RUNTIME/wsprobe.log" ||
	fail "wsprobe did not report active_index 2"
grep -E 'active_index|^  \[2\]' "$RUNTIME/wsprobe.log" | sed 's/^/  /'

echo "RESULT: p4-1 acceptance passed (ext-workspace -> M_NEW_DESK -> \$[desk.n])"
