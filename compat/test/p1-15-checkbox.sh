#!/bin/sh
#
# P1-15 acceptance: CheckBox widget (render/toggle/Value) and
# locale-effective GetTitle.
#   - ExecDialog: unknown_lines=0, both checkboxes visible with their
#     labels (leading spaces preserved through ChangeLocaleTitle(GetTitle))
#   - synthetic script: Value 0/1 parsed, checked box draws the cross
#   - clicking toggles 0->1 and 1->0
#
# Usage: compat/test/p1-15-checkbox.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
LABWC_CONF="${LABWC_CONF:-$ROOT/build/labwc}"
RUNTIME="${POC_RUNTIME:-/tmp/nscde-p1-15-runtime}"
EXECDIALOG="$ROOT/vendor/nscde/lib/scripts/ExecDialog"
CHECKBOX_SCRIPT="$HERE/p1-15-checkbox.script"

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

run_shot() {
	# $1 script, $2 log, $3 png, rest env
	SCRIPT=$1
	LOG=$2
	PNG=$3
	shift 3
	rm -f "$PNG"
	env "$@" XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
		NSCDE_WLV_DUMP=1 "$BUILD/compatd/compatd" \
		--vendor "$ROOT/vendor" \
		--module "$BUILD/libfvwmscript/fvwmscript-wl" \
		--script "$SCRIPT" >"$LOG" 2>&1 &
	CP=$!
	sleep 2
	XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY=wayland-0 \
		timeout 3 grim -o HEADLESS-1 "$PNG" 2>/dev/null
	kill "$CP" 2>/dev/null
	wait "$CP" 2>/dev/null
	[ -s "$PNG" ] || fail "screenshot missing ($PNG)"
}

echo "== ExecDialog checkboxes =="
run_shot "$EXECDIALOG" "$RUNTIME/exec.log" "$RUNTIME/exec.png" NSCDE_X=1
grep -q 'unknown_lines=0' "$RUNTIME/exec.log" ||
	fail "Value property still unparsed"
grep -q "after-init widget 2 .* locale=' Execute in terminal'" \
	"$RUNTIME/exec.log" || fail "GetTitle did not preserve the locale title"
grep -q "after-init widget 3 .* locale=' Leave this dialog open'" \
	"$RUNTIME/exec.log" || fail "widget 3 locale title lost"
grep -q 'after-init widget 2 .* value=0' "$RUNTIME/exec.log" ||
	fail "widget 2 Value missing"

python3 - "$RUNTIME/exec.png" <<'PY' || exit 1
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
px = img.load()
w, h = img.size
bg = (73, 146, 167)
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
for name, bx in (('widget2', 20), ('widget3', 190)):
    relief = 0
    for y in range(top + 86, top + 114):
        for x in range(left + bx, left + bx + 28):
            if 0 <= x < w and 0 <= y < h and px[x, y] in (shadow, hili):
                relief += 1
    if relief < 100:
        print('%s checkbox relief missing (%d)' % (name, relief),
              file=sys.stderr)
        sys.exit(1)
print('execdialog checkbox relief: ok')
PY

echo "== synthetic Value + cross =="
run_shot "$CHECKBOX_SCRIPT" "$RUNTIME/cb.log" "$RUNTIME/cb.png" NSCDE_X=1
grep -q 'after-init widget 1 .* value=0' "$RUNTIME/cb.log" ||
	fail "widget 1 Value 0 not parsed"
grep -q 'after-init widget 2 .* value=1' "$RUNTIME/cb.log" ||
	fail "widget 2 Value 1 not parsed"

python3 - "$RUNTIME/cb.png" <<'PY' || exit 1
import sys
from PIL import Image

img = Image.open(sys.argv[1]).convert('RGB')
px = img.load()
w, h = img.size
bg = (73, 146, 167)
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
counts = {}
for name, by in (('unchecked', 8), ('checked', 36)):
    light = 0
    for y in range(top + by, top + by + 28):
        for x in range(left + 10, left + 38):
            if 0 <= x < w and 0 <= y < h:
                r, g, b = px[x, y]
                if r > 200 and g > 200 and b > 200:
                    light += 1
    counts[name] = light
if counts['checked'] < 30:
    print('checked cross missing (%d)' % counts['checked'], file=sys.stderr)
    sys.exit(1)
if counts['unchecked'] > 10:
    print('unchecked box unexpectedly has a cross (%d)' %
          counts['unchecked'], file=sys.stderr)
    sys.exit(1)
print('checkbox pixels: unchecked=%d checked=%d' %
      (counts['unchecked'], counts['checked']))
PY

echo "== toggling =="
run_shot "$CHECKBOX_SCRIPT" "$RUNTIME/toggle-on.log" "$RUNTIME/t.png" \
	NSCDE_POC_AUTOCLICK=600 NSCDE_POC_AUTOCLICK_ID=1
grep -q 'CheckBox 1 value=1' "$RUNTIME/toggle-on.log" ||
	fail "click did not check widget 1"
run_shot "$CHECKBOX_SCRIPT" "$RUNTIME/toggle-off.log" "$RUNTIME/t2.png" \
	NSCDE_POC_AUTOCLICK=600 NSCDE_POC_AUTOCLICK_ID=2
grep -q 'CheckBox 2 value=0' "$RUNTIME/toggle-off.log" ||
	fail "click did not uncheck widget 2"

echo "RESULT: p1-15 acceptance passed (CheckBox render/toggle/Value, locale GetTitle)"
