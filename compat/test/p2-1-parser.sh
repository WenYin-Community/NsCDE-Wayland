#!/bin/sh
#
# P2-1 acceptance: vendored fvwm3 parser builds and parses NsCDE scripts.
#   - compat-parse-probe reports the expected headers for the three gate
#     scripts
#   - 38 of 39 vendored scripts parse; DefaultApps is rejected at line 22
#     because an awk snippet embeds braces inside a {} string (invalid in
#     the real fvwm3 grammar as well)
#
# Usage: compat/test/p2-1-parser.sh
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
PROBE="$BUILD/parser/compat-parse-probe"
SCRIPTS="$ROOT/vendor/nscde/lib/scripts"

fail() {
	printf 'FAIL: %s\n' "$*" >&2
	exit 1
}

[ -x "$PROBE" ] || fail "compat-parse-probe not built; run make compat"

check() {
	# $1 script, $2 expected substring
	out=$("$PROBE" "$SCRIPTS/$1" 2>/dev/null)
	[ $? -eq 0 ] || fail "$1 did not parse"
	printf '%s\n' "$out" | grep -q "$2" ||
		fail "$1 mismatch: $out"
	echo "  $1: $out"
}

echo "== gate scripts =="
check ActionForm "title='Question' size=400x134 objects=6"
check InputForm "title='User Input Required' size=320x124 objects=7"
check ExecDialog "title='Execute a command ...' size=386x174 objects=8"

echo "== all vendored scripts =="
ok=0
fail_count=0
for f in "$SCRIPTS"/*; do
	if "$PROBE" "$f" >/dev/null 2>&1; then
		ok=$((ok + 1))
	else
		fail_count=$((fail_count + 1))
		name=$(basename "$f")
		[ "$name" = "DefaultApps" ] || fail "$name unexpectedly failed"
	fi
done
[ "$ok" = "38" ] || fail "expected 38 parsed scripts, got $ok"
[ "$fail_count" = "1" ] || fail "expected only DefaultApps to fail"
echo "  parsed=$ok rejected=$fail_count (DefaultApps)"

echo "== vendor script bug documented =="
"$PROBE" "$SCRIPTS/DefaultApps" 2>&1 |
	grep -q 'Line 22: syntax error' ||
	fail "DefaultApps failure reason changed"

echo "RESULT: p2-1 acceptance passed (compat-parser builds; 38/39 scripts parse)"
