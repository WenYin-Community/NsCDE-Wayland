#!/bin/sh
#
# P4-6 acceptance: embedded applet click forwarding.
#
# nscde-paneld maps panel pointer hits onto embedded applet slots and
# calls fvwm_applet_click(); the applet dispatches its widget case and the
# subsurface is redrawn. Headless hook: NSCDE_PANEL_AUTOCLICK_APPLET=0
# clicks the slot centre after 600 ms.
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p4-6-runtime}"
PANELD="$BUILD/panel/nscde-paneld"
SCRIPT="$HERE/p4-6-applet.script"

fail() {
	printf 'FAIL: %s\n' "$*" >&2
	exit 1
}

cleanup() {
	[ -n "${LABWC_PID:-}" ] && kill "$LABWC_PID" 2>/dev/null
	rm -rf "$RUNTIME"
}

trap 'cleanup' EXIT INT TERM

[ -x "$PANELD" ] || fail "nscde-paneld not built; run make compat"
[ -f "$SCRIPT" ] || fail "applet script missing"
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

XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
NSCDE_PANEL_AUTOEXIT_MS=1600 NSCDE_PANEL_AUTOCLICK_MS=600 \
NSCDE_PANEL_AUTOCLICK_APPLET=0 \
"$PANELD" --vendor "$ROOT/vendor" --applet "$SCRIPT" \
	>"$RUNTIME/run.log" 2>&1
RC=$?
[ "$RC" = "0" ] || fail "paneld exited rc=$RC"

echo "== applet click logs =="
grep -q "applet: parsed 'Applet Click Test' 120x60" "$RUNTIME/run.log" ||
	fail "applet was not parsed"
grep -q "applet: embedded via wl_subsurface" "$RUNTIME/run.log" ||
	fail "applet was not embedded"
grep -q "applet autoclick slot 0" "$RUNTIME/run.log" ||
	fail "applet click was not forwarded"
grep -q "ChangeTitle 2 = 'CLICK-OK'" "$RUNTIME/run.log" ||
	fail "applet widget case did not run"
grep -q 'autoexit after ' "$RUNTIME/run.log" ||
	fail "paneld did not exit cleanly"
sed 's/^/  /' "$RUNTIME/run.log" | grep -E 'applet|ChangeTitle'

echo "RESULT: p4-6 acceptance passed (panel click forwarded to embedded applet)"
