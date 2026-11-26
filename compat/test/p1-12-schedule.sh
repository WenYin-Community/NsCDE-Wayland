#!/bin/sh
#
# P1-12/P1-13 acceptance: Schedule execution, SendToModule alias,
# inbound M_STRING dispatch and ChangeColorset.
#   - compatd executes due Schedule commands (InfoStoreAdd case)
#   - module alias is the script basename (InputForm), so
#     "SendToModule InputForm ..." routes
#   - the module parses M_STRING "SendString <wid> <sig> <text>", sets
#     LastString and dispatches the signal
#   - ChangeColorset from the dispatched case updates widget colorsets
#
# Usage: compat/test/p1-12-schedule.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-12-runtime}"
INPUTFORM="$ROOT/vendor/nscde/lib/scripts/InputForm"
SCHEDULE_SCRIPT="$HERE/p1-12-schedule.script"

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
[ -f "$INPUTFORM" ] || fail "InputForm not vendored"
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

echo "== Schedule command execution =="
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
timeout 3 "$BUILD/compatd/compatd" --vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$SCHEDULE_SCRIPT" >"$RUNTIME/schedule.log" 2>&1

grep -q 'timer due: InfoStoreAdd p1_12.value 7' "$RUNTIME/schedule.log" ||
	fail "Schedule timer did not fire"
grep -q 'InfoStoreAdd p1_12.value=7' "$RUNTIME/schedule.log" ||
	fail "Schedule command was not executed"

echo "== alias + M_STRING + ChangeColorset (InputForm workaround) =="
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
timeout 4 "$BUILD/compatd/compatd" --vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" --script "$INPUTFORM" \
	--args "Prompt Seed InputDemo stdalone Nop Nop" \
	>"$RUNTIME/workaround.log" 2>&1

grep -q "spawned module 'InputForm'" "$RUNTIME/workaround.log" ||
	fail "module alias is not the script basename"
grep -q 'timer due: SendToModule InputForm SendString 10 1 workaround' \
	"$RUNTIME/workaround.log" || fail "workaround timer missing"
grep -q 'SendToModule -> InputForm: SendString 10 1 workaround' \
	"$RUNTIME/workaround.log" ||
	fail "SendToModule did not route to InputForm"
grep -q "SendString widget 10 signal 1 last='workaround'" \
	"$RUNTIME/workaround.log" ||
	fail "inbound M_STRING not parsed"
grep -q 'dispatch widget 10 signal 1' "$RUNTIME/workaround.log" ||
	fail "M_STRING signal not dispatched"
grep -q 'ChangeColorset 10 = 20' "$RUNTIME/workaround.log" ||
	fail "ChangeColorset 10 not executed"
grep -q 'ChangeColorset 2 = 20' "$RUNTIME/workaround.log" ||
	fail "ChangeColorset 2 not executed"

echo "RESULT: p1-12/p1-13 acceptance passed (Schedule, alias, M_STRING, ChangeColorset)"
