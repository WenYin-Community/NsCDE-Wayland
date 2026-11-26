/*
 * compat-parse-probe: parse an FvwmScript file with the vendored fvwm3
 * grammar and print a one-line summary.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>

#include "parser-entry.h"

int main(int argc, char **argv)
{
	struct compat_parse_result result;
	char stats[4096];
	const char *name;

	if (argc < 2) {
		fprintf(stderr, "usage: %s SCRIPT\n", argv[0]);
		return 2;
	}
	name = strrchr(argv[1], '/');
	name = name != NULL ? name + 1 : argv[1];

	if (compat_parse_script(argv[1], name, &result) != 0) {
		printf("PARSE-FAIL %s\n", argv[1]);
		return 1;
	}
	if (compat_format_stats(stats, sizeof(stats)) != 0) {
		printf("ok=1 title='%s' size=%dx%d objects=%d\n",
			result.title, result.width, result.height,
			result.objects);
		return 0;
	}
	printf("ok=1 title='%s' size=%dx%d %s\n", result.title,
		result.width, result.height, stats);
	return 0;
}
