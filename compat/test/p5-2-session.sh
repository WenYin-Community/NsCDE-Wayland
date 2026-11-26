#!/bin/sh
#
# P5-2 acceptance: nscde-wayland session integration.
#
# 1) compatd standby mode: started without --script it must stay alive
#    (no "no modules left, exiting") and wait for Module/LaunchScript.
# 2) autostart starts compatd, nscde-paneld (FrontPanel + SNI) and
#    nscde-wallpaper (conditionally).
# 3) `make install DESTDIR=...` installs the four compat binaries and the
#    vendored nscde tree.
# 4) nscde-verify recognises the new binaries and data.
#
# Usage: compat/test/p5-2-session.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p5-2-runtime}"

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
[ -d "$LABWC_CONF" ] || fail "labwc config missing; run make"

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME"
chmod 700 "$RUNTIME"

echo "== compatd standby mode =="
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
	"$BUILD/compatd/compatd" --vendor "$ROOT/vendor" \
	--module "$BUILD/libfvwmscript/fvwmscript-wl" \
	>"$RUNTIME/standby.log" 2>&1 &
COMPATD_PID=$!
sleep 0.8
kill -0 "$COMPATD_PID" 2>/dev/null ||
	fail "compatd exited in standby mode"
grep -q 'standby mode' "$RUNTIME/standby.log" ||
	fail "standby log missing"
grep -q 'no modules left, exiting' "$RUNTIME/standby.log" &&
	fail "compatd exited when no modules were left"
kill -TERM "$COMPATD_PID" 2>/dev/null
wait "$COMPATD_PID" 2>/dev/null
COMPATD_PID=
kill "$LABWC_PID" 2>/dev/null
LABWC_PID=
sed 's/^/  /' "$RUNTIME/standby.log" | grep -E 'standby|workspace|toplevel|config' | head -8

echo "== autostart =="
grep -q 'compatd" --vendor' "$LABWC_CONF/autostart" ||
	fail "autostart does not start compatd"
grep -q 'nscde-paneld" --vendor' "$LABWC_CONF/autostart" ||
	fail "autostart does not start nscde-paneld"
grep -q 'nscde-wallpaper" --dir' "$LABWC_CONF/autostart" ||
	fail "autostart does not start nscde-wallpaper"
grep -q '@BINDIR@\|@DATADIR@' "$LABWC_CONF/autostart" &&
	fail "autostart still contains template variables"
grep -nE 'compatd|nscde-paneld|nscde-wallpaper' "$LABWC_CONF/autostart" |
	sed 's/^/  /'

echo "== make install =="
STAGE="$RUNTIME/stage"
make -C "$ROOT" install DESTDIR="$STAGE" PREFIX=/usr/local \
	>"$RUNTIME/install.log" 2>&1 ||
	fail "make install failed (tail: $(tail -3 "$RUNTIME/install.log" | tr '\n' ' '))"
for bin in compatd fvwmscript-wl nscde-paneld nscde-wallpaper; do
	[ -x "$STAGE/usr/local/bin/$bin" ] ||
		fail "installed binary missing: $bin"
done
[ -f "$STAGE/usr/local/share/nscde-wayland/vendor/nscde/data/fvwm/Main.fvwmconf" ] ||
	fail "vendored Main.fvwmconf not installed"
[ -f "$STAGE/usr/local/share/nscde-wayland/vendor/nscde/lib/scripts/ActionForm" ] ||
	fail "vendored scripts not installed"
echo "  binaries + vendor tree installed"

echo "== nscde-verify =="
NSCDE_BINDIR="$STAGE/usr/local/bin" \
NSCDE_WAYLAND_DATADIR="$STAGE/usr/local/share/nscde-wayland" \
NSCDE_THEMEDIR="$STAGE/usr/local/share/themes/NsCDE/openbox-3" \
	sh "$STAGE/usr/local/bin/nscde-verify" >"$RUNTIME/verify.log" 2>&1
VERIFY_RC=$?
grep -q 'OK   compat service daemon' "$RUNTIME/verify.log" ||
	fail "verify did not report compatd"
grep -q 'OK   FvwmScript module frontend' "$RUNTIME/verify.log" ||
	fail "verify did not report fvwmscript-wl"
grep -q 'OK   FrontPanel.actions' "$RUNTIME/verify.log" ||
	fail "verify did not report FrontPanel.actions"
grep -q 'OK   FvwmScript scripts (39)' "$RUNTIME/verify.log" ||
	fail "verify did not report the vendored scripts"
grep -E 'compat service daemon|FvwmScript module frontend|FrontPanel host|per-desk wallpaper|FrontPanel.actions|FvwmScript scripts' \
	"$RUNTIME/verify.log" | sed 's/^/  /'
echo "  verify rc=$VERIFY_RC (optional dependency checks may fail)"

echo "RESULT: p5-2 acceptance passed (standby, autostart, install, verify)"
