#!/bin/sh
#
# P3-4 acceptance: script-to-script IPC (LaunchScript/SendToScript/
# ReceivFromScript) routed through compatd.
#
# 1) synthetic parent -> child: LaunchScript returns a numeric id, the
#    child reports "ready" to GetScriptFather (fvwm3 maps father to 0,
#    compatd resolves 0 to the sender's father id).
# 2) real InputForm round trip: the parent launches InputForm with
#    OpMode != stdalone and receives the OK button's GetTitle text via
#    SendToScript (GetScriptFather); the headless test auto-clicks
#    InputForm widget 4 after 800 ms.
#
# Usage: compat/test/p3-4-ipc.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p3-4-runtime}"

fail() {
	printf 'FAIL: %s\n' "$*" >&2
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

run_case() {
	# $1 = label, $2 = script path, $3 = extra env assignments
	log="$RUNTIME/$1.log"
	env $3 HOME="$RUNTIME/home" XDG_RUNTIME_DIR="$RUNTIME" \
		WAYLAND_DISPLAY=wayland-0 NSCDE_POC_AUTOEXIT_MS=2500 \
		timeout 15 "$BUILD/compatd/compatd" \
		--vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$2" >"$log" 2>&1
	rc=$?
	[ "$rc" = "0" ] || fail "$1 run exited rc=$rc (tail: $(tail -3 "$log" | tr '\n' ' '))"
}

echo "== synthetic parent -> child =="
sed "s|@CHILD@|$HERE/p3-4-ipc-child.script|" \
	"$HERE/p3-4-ipc-parent.script" >"$RUNTIME/parent.script"
run_case synthetic "$RUNTIME/parent.script" ""
grep -q "LaunchScript '.*p3-4-ipc-child.script' -> id" \
	"$RUNTIME/synthetic.log" ||
	fail "child was not launched"
grep -q "ChangeTitle 2 = 'LAUNCH-OK'" "$RUNTIME/synthetic.log" ||
	fail "LaunchScript did not return an id"
grep -q "ScriptMessage [0-9]* -> [0-9]*: ready" "$RUNTIME/synthetic.log" ||
	fail "child message was not routed"
grep -q "ChangeTitle 3 = 'IPC-OK'" "$RUNTIME/synthetic.log" ||
	fail "parent did not receive the child message"
grep -E "LaunchScript .* -> id|ChangeTitle [23] =" "$RUNTIME/synthetic.log" |
	sed 's/^/  /'

echo "== InputForm -> father round trip =="
run_case inputform "$HERE/p3-4-input-parent.script" \
	"NSCDE_POC_AUTOCLICK=800 NSCDE_POC_AUTOCLICK_ID=4"
grep -q "LaunchScript 'InputForm' -> id" "$RUNTIME/inputform.log" ||
	fail "InputForm was not launched"
grep -q "ChangeTitle 2 = 'INPUT-LAUNCH-OK'" "$RUNTIME/inputform.log" ||
	fail "InputForm launch id missing"
grep -q "SendToScript .*: Hello" "$RUNTIME/inputform.log" ||
	fail "InputForm did not SendToScript the OK text"
grep -q "ChangeTitle 3 = 'INPUT-IPC-OK'" "$RUNTIME/inputform.log" ||
	fail "parent did not receive InputForm text"
grep -E "LaunchScript .* -> id|SendToScript|ChangeTitle [23] =" \
	"$RUNTIME/inputform.log" | sed 's/^/  /'

echo "RESULT: p3-4 acceptance passed (LaunchScript/SendToScript/ReceivFromScript)"
