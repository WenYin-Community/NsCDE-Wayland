#!/bin/sh
#
# P5-1 acceptance: compatd FVWM command coverage.
#
# A test script issues (via Do) PipeRead, Read, Style, Restart and desk
# variables; compatd must execute them:
#   - PipeRead runs a shell and executes each output line
#   - Read loads a FVWM config file command by command
#   - Style is recorded (labwc has no runtime style injection)
#   - Restart reloads the vendored configuration and re-broadcasts
#     colorsets (39)
#   - $[desk.n]/$[page.nx]/$[page.ny] default to 0/0/0
# Configuration-time PipeRead from Main.fvwmconf must also run
# (get_logical_screens emits 31 lines).
#
# Usage: compat/test/p5-1-commands.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p5-1-runtime}"
TEMPLATE="$HERE/p5-1-commands.script"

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
[ -f "$TEMPLATE" ] || fail "test script missing"
[ -d "$LABWC_CONF" ] || fail "labwc config missing; run make"

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME/home/.NsCDE"
chmod 700 "$RUNTIME" "$RUNTIME/home"

printf 'InfoStoreAdd p5.read done\n' >"$RUNTIME/read.conf"
sed "s|@READFILE@|$RUNTIME/read.conf|" "$TEMPLATE" \
	>"$RUNTIME/script.fvwmscript"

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
NSCDE_POC_AUTOEXIT_MS=1500 \
timeout 10 "$BUILD/compatd/compatd" \
	--vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	--script "$RUNTIME/script.fvwmscript" >"$RUNTIME/run.log" 2>&1
RC=$?
[ "$RC" = "0" ] || fail "compatd run exited rc=$RC"

echo "== command logs =="
grep -q 'InfoStoreAdd p5.pipe=hello' "$RUNTIME/run.log" ||
	fail "PipeRead output was not executed"
grep -q 'PipeRead: echo InfoStoreAdd p5.pipe hello (1 line(s))' \
	"$RUNTIME/run.log" || fail "PipeRead did not report one line"
grep -q 'InfoStoreAdd p5.read=done' "$RUNTIME/run.log" ||
	fail "Read file commands were not executed"
grep -q 'Read: .*read.conf (1 line(s))' "$RUNTIME/run.log" ||
	fail "Read did not report one line"
grep -q 'Style: \* Colorset 22 (labwc: no runtime style)' \
	"$RUNTIME/run.log" || fail "Style was not handled"
grep -q 'InfoStoreAdd p5.desk=0' "$RUNTIME/run.log" ||
	fail "\$[desk.n] did not expand to 0"
grep -q 'InfoStoreAdd p5.page=0x0' "$RUNTIME/run.log" ||
	fail "\$[page.nx]/\$[page.ny] did not expand to 0x0"
grep -q 'Restart: configuration reloaded (39 colorsets)' \
	"$RUNTIME/run.log" || fail "Restart did not reload the configuration"
grep -q 'PipeRead(config): .*get_logical_screens' "$RUNTIME/run.log" ||
	fail "configuration-time PipeRead did not run"
grep -q 'window ready' "$RUNTIME/run.log" ||
	fail "module window did not become ready"
sed 's/^/  /' "$RUNTIME/run.log" |
	grep -E 'PipeRead|Read:|Style:|Restart:|p5\.|window ready'

echo "RESULT: p5-1 acceptance passed (Read/PipeRead/Style/Restart/desk vars)"
