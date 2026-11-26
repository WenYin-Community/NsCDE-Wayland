/*
 * Entry point for the vendored fvwm3 FvwmScript parser.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "parser-entry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "types.h"

extern FILE *yyin;
extern int yyparse(void);
extern ScriptProp *scriptprop;
extern int nbobj;
extern char *ScriptName;
void InitVarGlob(void);

int compat_parse_script(const char *path, const char *script_name,
	struct compat_parse_result *result)
{
	FILE *fp;
	int rc;

	if (path == NULL || result == NULL) {
		return -1;
	}
	memset(result, 0, sizeof(*result));

	fp = fopen(path, "r");
	if (fp == NULL) {
		return -1;
	}

	if (ScriptName != NULL) {
		free(ScriptName);
	}
	ScriptName = strdup(script_name != NULL ? script_name : path);

	InitVarGlob();
	yyin = fp;
	rc = yyparse();
	fclose(fp);
	yyin = NULL;

	if (rc != 0) {
		return -1;
	}

	result->ok = 1;
	if (scriptprop != NULL && scriptprop->titlewin != NULL) {
		snprintf(result->title, sizeof(result->title), "%s",
			scriptprop->titlewin);
	}
	if (scriptprop != NULL) {
		result->width = scriptprop->width;
		result->height = scriptprop->height;
	}
	result->objects = nbobj + 1;
	return 0;
}
