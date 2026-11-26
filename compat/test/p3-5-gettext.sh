#!/bin/sh
#
# P3-5 acceptance: gettext catalog support.
#
# The parser's FGettext shim now binds libintl domains from the script's
# UseGettext path (with $VAR expansion) and the runtime Gettext() function
# goes through the same catalog. The test compiles the vendored
# NsCDE-BackdropMgr zh_CN catalog with msgfmt, points a test script at it,
# and checks the translated title in both parser paths.
#
# Usage: compat/test/p3-5-gettext.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p3-5-runtime}"
PO="$ROOT/vendor/nscde/po/NsCDE-BackdropMgr.zh_CN.po"
EXPECTED="样式管理器 - 背景"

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

command -v msgfmt >/dev/null 2>&1 || fail "msgfmt not available"
[ -x "$BUILD/compatd/compatd" ] || fail "compatd not built; run make compat"
[ -f "$PO" ] || fail "vendored catalog missing"
[ -d "$LABWC_CONF" ] || fail "labwc config missing; run make"

rm -rf "$RUNTIME"
mkdir -p "$RUNTIME/home/.NsCDE" "$RUNTIME/locale/zh_CN/LC_MESSAGES"
chmod 700 "$RUNTIME" "$RUNTIME/home"

msgfmt -o "$RUNTIME/locale/zh_CN/LC_MESSAGES/NsCDE-BackdropMgr.mo" "$PO" ||
	fail "msgfmt failed"
sed "s|@LOCALE@|$RUNTIME/locale|" "$HERE/p3-5-gettext.script" \
	>"$RUNTIME/gettext.script"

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
	# $1 = label, $2 = parser setting
	log="$RUNTIME/$1.log"
	env LC_ALL=zh_CN.UTF-8 LANGUAGE=zh_CN \
		NSCDE_WL_PARSER="$2" HOME="$RUNTIME/home" \
		XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
		NSCDE_POC_AUTOEXIT_MS=800 timeout 8 \
		"$BUILD/compatd/compatd" --vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$RUNTIME/gettext.script" >"$log" 2>&1
	rc=$?
	[ "$rc" = "0" ] || fail "$1 run exited rc=$rc"
	grep -q "ChangeTitle 2 = '$EXPECTED'" "$log" ||
		fail "$1: translation missing (got: $(grep -o \
			"ChangeTitle 2 = '.*'" "$log" | tail -1))"
	grep -o "ChangeTitle 2 = '.*'" "$log" | tail -1 | sed 's/^/  /'
}

echo "== fvwm parser =="
run_case fvwm ""

echo "== hand parser =="
run_case hand "hand"

echo "RESULT: p3-5 acceptance passed (gettext catalog bound for both parsers)"
