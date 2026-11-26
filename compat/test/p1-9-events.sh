#!/bin/sh
#
# P1-9 acceptance: SendSignal / Quit / Key semantics with ActionForm.
#   - click OK (widget 4): SendSignal 4 1 -> Do $Action1 -> Quit
#   - click Cancel (widget 5): SendSignal 5 1 -> If $Action2==Nop -> Quit
#   - key Escape: binding -> widget 5 signal 1 -> Quit
#   - key Return: binding -> widget 4 signal 1 -> Do $Action1 (no quit)
#
# Usage: compat/test/p1-9-events.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-9-runtime}"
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

run_case() {
	# $1 = name, rest = env assignments
	NAME=$1
	shift
	env "$@" XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
		timeout 5 "$BUILD/compatd/compatd" \
		--vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$ACTIONFORM" \
		--args "Nop OK Cancel Demo Nop Nop" >"$RUNTIME/$NAME.log" 2>&1
}

echo "== key bindings registered =="
run_case bindings NSCDE_POC_AUTOCLICK=999999
grep -q 'Key Escape mods=1 -> widget 5 signal 1' "$RUNTIME/bindings.log" ||
	fail "Escape binding missing"
grep -q 'Key Return mods=1 -> widget 4 signal 1' "$RUNTIME/bindings.log" ||
	fail "Return binding missing"

echo "== click OK (widget 4) =="
run_case click-ok NSCDE_POC_AUTOCLICK=600 NSCDE_POC_AUTOCLICK_ID=4
grep -q 'dispatch widget 4 signal -1' "$RUNTIME/click-ok.log" ||
	fail "OK SingleClic not dispatched"
grep -q 'SendSignal 4 1' "$RUNTIME/click-ok.log" ||
	fail "OK did not SendSignal 4 1"
grep -q 'Do -> Nop' "$RUNTIME/click-ok.log" ||
	fail "OK action1 not executed"
grep -q 'Quit: exiting script' "$RUNTIME/click-ok.log" ||
	fail "OK did not quit"
grep -q 'no modules left, exiting' "$RUNTIME/click-ok.log" ||
	fail "module did not exit after OK"

echo "== click Cancel (widget 5) =="
run_case click-cancel NSCDE_POC_AUTOCLICK=600 NSCDE_POC_AUTOCLICK_ID=5
grep -q 'SendSignal 5 1' "$RUNTIME/click-cancel.log" ||
	fail "Cancel did not SendSignal 5 1"
grep -q 'dispatch widget 5 signal 1' "$RUNTIME/click-cancel.log" ||
	fail "Cancel case 1 not dispatched"
grep -q 'Quit: exiting script' "$RUNTIME/click-cancel.log" ||
	fail "Cancel did not reach Quit"
grep -q 'no modules left, exiting' "$RUNTIME/click-cancel.log" ||
	fail "module did not exit after Cancel"

echo "== key Escape =="
run_case key-escape NSCDE_POC_AUTOKEY=Escape
grep -q 'autotrigger: key Escape' "$RUNTIME/key-escape.log" ||
	fail "Escape not injected"
grep -q 'dispatch widget 5 signal 1' "$RUNTIME/key-escape.log" ||
	fail "Escape binding did not dispatch widget 5 signal 1"
grep -q 'Quit: exiting script' "$RUNTIME/key-escape.log" ||
	fail "Escape did not reach Quit"

echo "== key Return (no quit) =="
run_case key-return NSCDE_POC_AUTOKEY=Return
grep -q 'autotrigger: key Return' "$RUNTIME/key-return.log" ||
	fail "Return not injected"
grep -q 'dispatch widget 4 signal 1' "$RUNTIME/key-return.log" ||
	fail "Return binding did not dispatch widget 4 signal 1"
grep -q 'Do -> Nop' "$RUNTIME/key-return.log" ||
	fail "Return did not execute action1"
if grep -q 'Quit: exiting script' "$RUNTIME/key-return.log"; then
	fail "Return must not quit (ActionForm has no Quit in case 1 of widget 4)"
fi

echo "RESULT: p1-9 acceptance passed (SendSignal, Quit, Key bindings)"
