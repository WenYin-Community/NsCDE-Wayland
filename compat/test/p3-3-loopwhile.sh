#!/bin/sh
#
# P3-3 acceptance: Loop/While bridging.
#
# The fvwm3 grammar stores Loop (type 15) and While (type 16) as Blocs.
# repr_bloc_to_lines now emits source-level `Loop ... Do` / `While ... Do`
# blocks and exec_lines_block executes them:
#   - While re-evaluates the condition before every iteration
#   - Loop assigns the loop variable from start to end (inclusive)
# The script adds 1..3 in a Loop and counts a While to 3, then changes
# widget titles; both the generated parser (default) and the hand parser
# must produce WHILE-OK / LOOP-OK.
#
# Usage: compat/test/p3-3-loopwhile.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p3-3-runtime}"
SCRIPT="$HERE/p3-3-loopwhile.script"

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

run_case() {
	# $1 = engine label, $2 = extra env
	log="$RUNTIME/$1.log"
	env $2 HOME="$RUNTIME/home" XDG_RUNTIME_DIR="$RUNTIME" \
		WAYLAND_DISPLAY=wayland-0 NSCDE_POC_AUTOEXIT_MS=1200 \
		timeout 8 "$BUILD/compatd/compatd" \
		--vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$SCRIPT" >"$log" 2>&1
	rc=$?
	[ "$rc" = "0" ] || fail "$1 run exited rc=$rc"
	grep -q "ChangeTitle 2 = 'WHILE-OK'" "$log" ||
		fail "$1: While result missing (tail: $(tail -3 "$log" | tr '\n' ' '))"
	grep -q "ChangeTitle 3 = 'LOOP-OK'" "$log" ||
		fail "$1: Loop result missing"
	grep -q "unsupported function\|unhandled instruction" "$log" &&
		fail "$1: unimplemented instruction encountered"
	grep -E "ChangeTitle [23] = '(WHILE|LOOP)" "$log" | sed 's/^/  /'
}

echo "== fvwm parser (default) =="
run_case fvwm "NSCDE_WL_PARSER="

echo "== hand parser =="
run_case hand "NSCDE_WL_PARSER=hand"

echo "RESULT: p3-3 acceptance passed (Loop/While execute in both parsers)"
