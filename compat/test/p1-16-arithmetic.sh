#!/bin/sh
#
# P1-16 acceptance: arithmetic functions and single-instruction If.
#   - Add(): ExecDialog init computes $pos=1 / $posmax=1
#   - single-line If/Then/Else: synthetic script takes the Then branch for
#     value 0 and the Else branch for value 1
#   - Ctrl+Return -> TerminalMode -> ChangeValue 2 = 1
#   - Shift+Return -> LeaveOpen -> ChangeValue 3 = 1
#
# Usage: compat/test/p1-16-arithmetic.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-16-runtime}"
EXECDIALOG="$ROOT/vendor/nscde/lib/scripts/ExecDialog"
SINGLEIF="$HERE/p1-16-singleif.script"
# Sandbox HOME so ExecDialog history writes do not touch the real ~/.NsCDE.
HOME_SANDBOX="$RUNTIME/home"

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
[ -f "$EXECDIALOG" ] || fail "ExecDialog not vendored"
[ -d "$LABWC_CONF" ] || fail "labwc config missing; run make"

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME" "$HOME_SANDBOX"
chmod 700 "$RUNTIME" "$HOME_SANDBOX"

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
	# $1 log, $2 script, rest env
	LOG=$1
	SCRIPT=$2
	shift 2
	env HOME="$HOME_SANDBOX" "$@" XDG_RUNTIME_DIR="$RUNTIME" \
		WAYLAND_DISPLAY=wayland-0 timeout 4 \
		"$BUILD/compatd/compatd" --vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$SCRIPT" >"$LOG" 2>&1
}

echo "== Add() ==="
run_case "$RUNTIME/init.log" "$EXECDIALOG" NSCDE_DUMP_ONLY=1
grep -q "Set \$pos = '1'" "$RUNTIME/init.log" ||
	fail "Add() did not produce 1"
grep -q "Set \$posmax = '1'" "$RUNTIME/init.log" ||
	fail "posmax not set"

echo "== single-instruction If Then/Else =="
run_case "$RUNTIME/if-then.log" "$SINGLEIF" \
	NSCDE_POC_AUTOCLICK=600 NSCDE_POC_AUTOCLICK_ID=1
grep -q 'ChangeValue 1 = 3' "$RUNTIME/if-then.log" ||
	fail "Then branch not executed (expected clamp 5->3)"
run_case "$RUNTIME/if-else.log" "$SINGLEIF" \
	NSCDE_POC_AUTOCLICK=600 NSCDE_POC_AUTOCLICK_ID=2
grep -q 'ChangeValue 2 = 0' "$RUNTIME/if-else.log" ||
	fail "Else branch not executed"

echo "== Ctrl+Return -> TerminalMode =="
run_case "$RUNTIME/terminal.log" "$EXECDIALOG" \
	NSCDE_POC_AUTOKEY=Return NSCDE_POC_AUTOKEY_MODS=C
grep -q "Set \$keystr = 'TerminalMode'" "$RUNTIME/terminal.log" ||
	fail "specific-modifier binding did not win over A"
grep -q 'ChangeValue 2 = 1' "$RUNTIME/terminal.log" ||
	fail "TerminalMode did not check the checkbox"
grep -q 'no modules left' "$RUNTIME/terminal.log" ||
	fail "TerminalMode flow did not quit"

echo "== Shift+Return -> LeaveOpen =="
run_case "$RUNTIME/leaveopen.log" "$EXECDIALOG" \
	NSCDE_POC_AUTOKEY=Return NSCDE_POC_AUTOKEY_MODS=S
grep -q "Set \$keystr = 'LeaveOpen'" "$RUNTIME/leaveopen.log" ||
	fail "LeaveOpen binding did not match"
grep -q 'ChangeValue 3 = 1' "$RUNTIME/leaveopen.log" ||
	fail "LeaveOpen did not check the checkbox"

echo "RESULT: p1-16 acceptance passed (Add, single-line If, modifier-specific keys)"
