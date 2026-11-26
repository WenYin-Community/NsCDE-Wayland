#!/bin/sh
#
# P2-2 acceptance: dual-parse comparison for the vendored NsCDE scripts.
#
# Compares per script, between the vendored fvwm3 parser (compat-parse-probe)
# and the hand-written parser (NSCDE_WLV_PARSE_STATS):
#   - objects count
#   - per-widget id:type:cases:dos list
#
# Expected outcome (2026-11-26):
#   - 20 scripts match exactly (all with <=16 widgets)
#   - 18 scripts differ only because the hand parser stops at MAX_WIDGETS=16;
#     the hand widget list must be a strict prefix of the generated one
#   - DefaultApps is rejected by the real grammar (invalid {} nesting),
#     the hand parser accepts it
#   - semantic mismatches: 0
#
# Usage: compat/test/p2-2-dual-parse.sh [--verbose]
#
set -u

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
BUILD="${COMPAT_BUILD:-$ROOT/compat/build}"
PROBE="$BUILD/parser/compat-parse-probe"
COMPATD="$BUILD/compatd/compatd"
MODULE="$BUILD/libfvwmscript/fvwmscript-wl"
SCRIPTS="$ROOT/vendor/nscde/lib/scripts"
VERBOSE=${1:-}

[ -x "$PROBE" ] || { echo "FAIL: compat-parse-probe not built" >&2; exit 1; }
[ -x "$COMPATD" ] || { echo "FAIL: compatd not built" >&2; exit 1; }

TMP=$(mktemp -d /tmp/nscde-p2-2.XXXXXX) || exit 1
trap 'rm -rf "$TMP"' EXIT INT TERM

gen_stats() {
	"$PROBE" "$1" 2>/dev/null |
		sed -n 's/^ok=1 .*\(objects=.*\)$/\1/p'
}

hand_stats() {
	NSCDE_WLV_PARSE_STATS=1 "$COMPATD" \
		--vendor "$ROOT/vendor" \
		--module "$MODULE" \
		--script "$1" 2>/dev/null |
		sed -n 's/^PARSE-STATS //p' |
		head -1
}

total=0
matched=0
trunc=0
semantic=0
gen_reject=0

for f in "$SCRIPTS"/*; do
	name=$(basename "$f")
	total=$((total + 1))
	g=$(gen_stats "$f")
	h=$(hand_stats "$f")

	if [ -z "$g" ]; then
		gen_reject=$((gen_reject + 1))
		[ "$VERBOSE" = "--verbose" ] &&
			printf 'REJECT %s (hand: %s)\n' "$name" "$h"
		continue
	fi
	if [ "$g" = "$h" ]; then
		matched=$((matched + 1))
		continue
	fi

	# Split "objects=N widgets=..." into counts and widget lists.
	g_obj=${g#objects=}; g_obj=${g_obj%% *}
	g_w=${g#*widgets=}
	h_w=${h#*widgets=}

	if [ "$g_w" = "$h_w" ]; then
		semantic=$((semantic + 1))
		printf 'SEMANTIC %s (same widgets, different objects field)\n' \
			"$name"
		continue
	fi
	case "$g_w" in
	"$h_w,"*)
		trunc=$((trunc + 1))
		if [ "$VERBOSE" = "--verbose" ]; then
			h_n=$(printf '%s' "$h_w" | awk -F, '{print NF}')
			printf 'TRUNC %s (hand has %s widgets)\n' "$name" "$h_n"
		fi
		;;
	*)
		semantic=$((semantic + 1))
		printf 'SEMANTIC %s\n  gen : %s\n  hand: %s\n' "$name" "$g" "$h"
		;;
	esac
done

echo "summary: total=$total matched=$matched trunc=$trunc semantic=$semantic gen_rejected=$gen_reject"

[ "$total" = "39" ] || { echo "FAIL: expected 39 scripts" >&2; exit 1; }
[ "$semantic" = "0" ] || { echo "FAIL: semantic mismatches found" >&2; exit 1; }
[ "$gen_reject" = "1" ] || { echo "FAIL: expected exactly DefaultApps rejected" >&2; exit 1; }
[ "$matched" -ge 20 ] || { echo "FAIL: too few exact matches ($matched)" >&2; exit 1; }
[ "$trunc" -ge 18 ] ||
	{ echo "FAIL: expected the 16-widget truncation set ($trunc)" >&2; exit 1; }

echo "RESULT: p2-2 acceptance passed (no semantic diffs; hand parser truncates at 16 widgets)"
