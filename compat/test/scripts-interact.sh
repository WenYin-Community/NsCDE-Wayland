#!/bin/sh
#
# 39-script interaction matrix (Phase 5, final gate).
#
# Runs every vendored NsCDE FvwmScript under one headless labwc session
# with the fvwm3 parser engine. The auto-trigger clicks the first widget
# that has an event case after 500 ms and the module exits at 900 ms, so
# every script must complete the handshake, map its window (or quit
# cleanly in Init) and dispatch a widget signal without timing out or
# crashing.
#
# Usage: compat/test/scripts-interact.sh [--verbose]
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-interact-runtime}"
SCRIPTS="$ROOT/vendor/nscde/lib/scripts"
HOME_SANDBOX="$RUNTIME/home"
VERBOSE=${1:-}

[ -x "$BUILD/compatd/compatd" ] || { echo "FAIL: compatd not built" >&2; exit 1; }
[ -d "$LABWC_CONF" ] || { echo "FAIL: labwc config missing" >&2; exit 1; }

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME" "$HOME_SANDBOX/.NsCDE" "$HOME_SANDBOX/bin"
chmod 700 "$RUNTIME" "$HOME_SANDBOX"

# Minimal xset stand-in: BeepMgr looks for a "bell" row, PowerSaveMgr for
# "Standby:" (the real X11 session has xset; headless has neither X nor
# DPMS). Both scripts then continue into their normal window loop.
cat >"$HOME_SANDBOX/bin/xset" <<'XSET'
#!/bin/sh
cat <<'OUT'
bell 50 400 100
Pointer Control:
  acceleration:  2/1    threshold:  4
Standby: 600 Suspend: 600 Off: 600
DPMS is Enabled
Monitor is On
OUT
XSET
chmod 755 "$HOME_SANDBOX/bin/xset"

XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY= \
WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 \
labwc -C "$LABWC_CONF" >"$RUNTIME/labwc.log" 2>&1 &
LABWC_PID=$!
cleanup() {
	kill "$LABWC_PID" 2>/dev/null
	pkill -f 'compat/build/libfvwmscript' 2>/dev/null
	rm -rf "$RUNTIME"
}
trap 'cleanup' EXIT INT TERM

i=0
while [ ! -e "$RUNTIME/wayland-0" ]; do
	i=$((i + 1))
	[ "$i" -gt 100 ] && { echo "FAIL: labwc did not start" >&2; exit 1; }
	sleep 0.1
done

total=0
window=0
quit=0
dispatched=0
failed=0
failed_names=""
nodispatch_names=""

args_for() {
	case "$1" in
	WSM|WSM-2|WSM-4|WSM-6|WSM-8) echo "4 2 2" ;;
	FpIconMgr|SubpanelMgr) echo "1" ;;
	SubpanelSettings) echo "NsCDE-Subpanel1" ;;
	WaitNotice) echo "A B C 5000" ;;
	*) echo "" ;;
	esac
}

for f in "$SCRIPTS"/*; do
	name=$(basename "$f")
	total=$((total + 1))
	log="$RUNTIME/$name.log"
	script_args=$(args_for "$name")

	if [ -n "$script_args" ]; then
		HOME="$HOME_SANDBOX" XDG_RUNTIME_DIR="$RUNTIME" \
		PATH="$HOME_SANDBOX/bin:$PATH" WAYLAND_DISPLAY=wayland-0 \
		NSCDE_POC_AUTOCLICK=500 NSCDE_POC_AUTOEXIT_MS=900 \
		timeout 6 "$BUILD/compatd/compatd" \
			--vendor "$ROOT/vendor" \
			--module "$BUILD/libfvwmscript/fvwmscript-wl" \
			--script "$f" --args "$script_args" >"$log" 2>&1
	else
		HOME="$HOME_SANDBOX" XDG_RUNTIME_DIR="$RUNTIME" \
		PATH="$HOME_SANDBOX/bin:$PATH" WAYLAND_DISPLAY=wayland-0 \
		NSCDE_POC_AUTOCLICK=500 NSCDE_POC_AUTOEXIT_MS=900 \
		timeout 6 "$BUILD/compatd/compatd" \
			--vendor "$ROOT/vendor" \
			--module "$BUILD/libfvwmscript/fvwmscript-wl" \
			--script "$f" >"$log" 2>&1
	fi
	rc=$?

	if grep -q 'window ready' "$log" &&
	    grep -q 'dispatch widget ' "$log"; then
		window=$((window + 1))
		dispatched=$((dispatched + 1))
		[ "$VERBOSE" = "--verbose" ] &&
			echo "OK    $name (window + dispatch)"
	elif grep -q 'Quit: exiting script' "$log"; then
		quit=$((quit + 1))
		[ "$VERBOSE" = "--verbose" ] &&
			echo "OK    $name (quit during init)"
	elif grep -q 'window ready' "$log"; then
		window=$((window + 1))
		nodispatch_names="$nodispatch_names $name"
		[ "$VERBOSE" = "--verbose" ] &&
			echo "OK    $name (window, no case widget)"
	else
		failed=$((failed + 1))
		failed_names="$failed_names $name"
		echo "FAIL  $name (rc=$rc)"
		if [ "$VERBOSE" = "--verbose" ]; then
			tail -8 "$log" | sed 's/^/      /'
		fi
	fi
done

echo "interact: total=$total window=$window quit_in_init=$quit " \
	"dispatched=$dispatched failed=$failed"
if [ "$failed" != "0" ]; then
	echo "failed:$failed_names" >&2
	echo "RESULT: interaction matrix FAILED" >&2
	exit 1
fi
if [ "$((window + quit))" != "$total" ]; then
	echo "RESULT: interaction matrix incomplete" >&2
	exit 1
fi
if [ "$dispatched" -lt 30 ]; then
	echo "dispatched:$nodispatch_names" >&2
	echo "RESULT: too few scripts dispatched interactions" >&2
	exit 1
fi
echo "RESULT: interaction matrix passed (all $total scripts started, " \
	"$dispatched dispatched signals)"
