/*
 * Entry point for the vendored fvwm3 FvwmScript parser.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef COMPAT_PARSER_ENTRY_H
#define COMPAT_PARSER_ENTRY_H

#include <stddef.h>

#define COMPAT_PARSE_TITLE_MAX 256

struct compat_parse_result {
	int ok;
	char title[COMPAT_PARSE_TITLE_MAX];
	int width;
	int height;
	int objects;
};

/*
 * Parse an FvwmScript file with the real fvwm3 grammar.
 * Returns 0 on success, -1 when the file cannot be opened/parsed.
 */
int compat_parse_script(const char *path, const char *script_name,
	struct compat_parse_result *result);

/*
 * Format per-object statistics of the last successful parse:
 *   objects=N widgets=id:type:cases:dos,...
 */
int compat_format_stats(char *out, size_t outsz);

#endif /* COMPAT_PARSER_ENTRY_H */
