#!/bin/sh
#
# ExecDialog acceptance gate (Phase 1).
#
# Covers the full standalone flow of the real NsCDE ExecDialog:
#   1. rendering: prompt, TextField, two CheckBoxes, Exec/Dismiss, separator
#   2. checkbox toggling (widget 2 and 3)
#   3. Exec: type a command, click Exec -> ksh93 runs it, history is
#      appended, the dialog quits (LeaveOpen unchecked)
#   4. history navigation: Up loads the previous command into the field
#   5. help: f_DisplayURL degrades to an "unavailable" log, no crash
#
# Usage: compat/test/execdialog-gate.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-execdialog-gate}"
EXECDIALOG="$ROOT/vendor/nscde/lib/scripts/ExecDialog"
HOME_SANDBOX="$RUNTIME/home"
MARKER=/tmp/nscde-execdialog-gate.txt

fail() {
	printf 'FAIL: %s\n' "$*" >&2
	cleanup
	exit 1
}

cleanup() {
	[ -n "${LABWC_PID:-}" ] && kill "$LABWC_PID" 2>/dev/null
	pkill -f 'compat/build/libfvwmscript' 2>/dev/null
	rm -f "$MARKER"
	[ "${NSCDE_KEEP:-0}" = "1" ] || rm -rf "$RUNTIME"
}

trap 'cleanup' EXIT INT TERM

[ -x "$BUILD/compatd/compatd" ] || fail "compatd not built; run make compat"
[ -f "$EXECDIALOG" ] || fail "ExecDialog not vendored"
[ -d "$LABWC_CONF" ] || fail "labwc config missing; run make"

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME" "$HOME_SANDBOX/.NsCDE"
chmod 700 "$RUNTIME" "$HOME_SANDBOX"
rm -f "$MARKER"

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

run_dlg() {
	# $1 log, rest env assignments
	LOG=$1
	shift
	env HOME="$HOME_SANDBOX" "$@" XDG_RUNTIME_DIR="$RUNTIME" \
		WAYLAND_DISPLAY=wayland-0 timeout 6 \
		"$BUILD/compatd/compatd" --vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$EXECDIALOG" >"$LOG" 2>&1
}

wait_for_file() {
	# $1 path, $2 grep pattern (optional), $3 timeout tenths (default 30)
	N=0
	LIMIT=${3:-30}
	while [ "$N" -lt "$LIMIT" ]; do
		if [ -f "$1" ]; then
			if [ $# -lt 2 ] || [ -z "${2:-}" ]; then
				return 0
			fi
			grep -q "$2" "$1" 2>/dev/null && return 0
		fi
		N=$((N + 1))
		sleep 0.1
	done
	return 1
}

echo "== 1/5 rendering =="
run_dlg "$RUNTIME/render.log" NSCDE_WLV_DUMP=1 NSCDE_RENDER_ONLY=1 &
RPID=$!
sleep 2
XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
	timeout 3 grim -o HEADLESS-1 "$RUNTIME/render.png" 2>/dev/null
wait "$RPID" 2>/dev/null
grep -q 'unknown_lines=0' "$RUNTIME/render.log" ||
	fail "unparsed syntax in ExecDialog"
grep -q 'after-init title=.Execute a command ...' "$RUNTIME/render.log" ||
	fail "window title missing"
[ -s "$RUNTIME/render.png" ] || fail "screenshot missing"

python3 - "$RUNTIME/render.png" <<'PY' || exit 1
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
px = img.load()
w, h = img.size
bg = (73, 146, 167)
box = (104, 111, 130)
shadow = (36, 73, 83)
hili = (173, 206, 215)
xs = []
ys = []
for y in range(h):
    for x in range(w):
        if px[x, y] == bg:
            xs.append(x)
            ys.append(y)
if not xs:
    print('window background not found', file=sys.stderr)
    sys.exit(1)
left, top = min(xs), min(ys)

def region_stats(x0, y0, x1, y1):
    stats = {'light': 0, 'relief': 0, 'box': 0}
    for y in range(top + y0, top + y1):
        for x in range(left + x0, left + x1):
            if 0 <= x < w and 0 <= y < h:
                c = px[x, y]
                if c == shadow or c == hili:
                    stats['relief'] += 1
                if c[0] > 150 and c[1] > 150 and c[2] > 150:
                    stats['light'] += 1
                if c == box:
                    stats['box'] += 1
    return stats

tf = region_stats(20, 48, 364, 81)
cb2 = region_stats(20, 86, 48, 114)
cb3 = region_stats(190, 86, 218, 114)
if tf['box'] < 1000:
    print('TextField background missing (%d)' % tf['box'], file=sys.stderr)
    sys.exit(1)
if cb2['relief'] < 100 or cb3['relief'] < 100:
    print('checkbox relief missing (%d/%d)' %
          (cb2['relief'], cb3['relief']), file=sys.stderr)
    sys.exit(1)
if cb2['light'] < 20:
    print('checkbox label missing (%d)' % cb2['light'], file=sys.stderr)
    sys.exit(1)
print('render: textfield=%d cb2=%d cb3=%d' %
      (tf['box'], cb2['relief'], cb3['relief']))
PY

echo "== 2/5 checkbox toggling =="
run_dlg "$RUNTIME/toggle2.log" NSCDE_POC_AUTOCLICK=700 \
	NSCDE_POC_AUTOCLICK_ID=2
grep -q 'CheckBox 2 value=1' "$RUNTIME/toggle2.log" ||
	fail "checkbox 2 does not toggle"
run_dlg "$RUNTIME/toggle3.log" NSCDE_POC_AUTOCLICK=700 \
	NSCDE_POC_AUTOCLICK_ID=3
grep -q 'CheckBox 3 value=1' "$RUNTIME/toggle3.log" ||
	fail "checkbox 3 does not toggle"

echo "== 3/5 Exec + history + quit =="
run_dlg "$RUNTIME/exec.log" \
	NSCDE_POC_AUTOFOCUS=4 \
	NSCDE_POC_AUTOTEXT="touch $MARKER; true" \
	NSCDE_POC_WAIT_EXEC=1 \
	NSCDE_POC_AUTOCLICK=1300 NSCDE_POC_AUTOCLICK_ID=5
grep -q "Do -> Exec exec /usr/sbin/ksh93 -c 'touch $MARKER; true & disown'" \
	"$RUNTIME/exec.log" || fail "Exec command not built"
grep -q "exec: /usr/sbin/ksh93 -c 'touch $MARKER; true & disown'" \
	"$RUNTIME/exec.log" || fail "execvp path not used"
wait_for_file "$MARKER" "" 30 || fail "command did not run (marker missing)"
wait_for_file "$HOME_SANDBOX/.NsCDE/.Exec-History" "touch $MARKER" 30 ||
	fail "history not appended"
grep -q 'Quit: exiting script' "$RUNTIME/exec.log" ||
	fail "Exec did not reach Quit"
grep -q 'no modules left' "$RUNTIME/exec.log" ||
	fail "module did not exit after Exec"

echo "== 4/5 history Up =="
printf 'oldcmd1\noldcmd2\n' >"$HOME_SANDBOX/.NsCDE/.Exec-History"
run_dlg "$RUNTIME/up.log" NSCDE_POC_AUTOKEY=Up
grep -q "Set \\\$pos = '3'" "$RUNTIME/up.log" ||
	fail "history position not initialised from the file"
grep -q "init: ChangeTitle 4 = 'oldcmd2'" "$RUNTIME/up.log" ||
	fail "Up did not load the previous command"
grep -q 'ChangeMinValue 4 = 9999' "$RUNTIME/up.log" ||
	fail "ChangeMinValue not executed after history load"

echo "== 5/5 help degradation =="
run_dlg "$RUNTIME/help.log" NSCDE_POC_AUTOKEY=Help
grep -q 'fvwm user function unavailable: f_DisplayURL' "$RUNTIME/help.log" ||
	fail "f_DisplayURL did not degrade with a log"
grep -q 'Quit: exiting script' "$RUNTIME/help.log" &&
	fail "help must not quit the dialog"

echo "RESULT: ExecDialog gate passed (render, toggles, exec/history, Up, help fallback)"
