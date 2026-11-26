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
extern TabObj *tabobj;
extern CaseObj *TabCObj;
extern Bloc **TabIObj;
extern char *ScriptName;
void InitVarGlob(void);

static int count_do_in_bloc(const Bloc *bloc, int depth)
{
	int count = 0;
	int i;

	if (bloc == NULL || depth > 16) {
		return 0;
	}
	for (i = 0; i <= bloc->NbInstr; i++) {
		const Instr *instr = &bloc->TabInstr[i];

		if (instr->Type == 1) {
			count++;
		} else if (instr->Type == 14 && instr->NbArg >= 2) {
			count += count_do_in_bloc(
				(const Bloc *)instr->TabArg[instr->NbArg - 2],
				depth + 1);
			count += count_do_in_bloc(
				(const Bloc *)instr->TabArg[instr->NbArg - 1],
				depth + 1);
		} else if ((instr->Type == 15 || instr->Type == 16) &&
		    instr->NbArg >= 1) {
			count += count_do_in_bloc(
				(const Bloc *)instr->TabArg[instr->NbArg - 1],
				depth + 1);
		}
	}
	return count;
}

int compat_format_stats(char *out, size_t outsz)
{
	size_t used = 0;
	int i;

	if (out == NULL || outsz == 0 || tabobj == NULL) {
		return -1;
	}
	out[0] = '\0';
	used += (size_t)snprintf(out + used, outsz - used, "objects=%d",
		nbobj + 1);
	used += (size_t)snprintf(out + used, outsz - used, " widgets=");
	for (i = 0; i <= nbobj; i++) {
		int cases = TabCObj != NULL && TabCObj[i].NbCase >= 0 ?
			TabCObj[i].NbCase + 1 : 0;
		int dos = 0;
		int c;

		for (c = 0; c < cases && TabIObj != NULL &&
		    TabIObj[i] != NULL; c++) {
			dos += count_do_in_bloc(&TabIObj[i][c], 0);
		}
		used += (size_t)snprintf(out + used, outsz - used,
			"%s%d:%s:%d:%d", i == 0 ? "" : ",", (*tabobj)[i].id,
			(*tabobj)[i].type != NULL ? (*tabobj)[i].type : "Unknown",
			cases, dos);
		if (used >= outsz) {
			return -1;
		}
	}
	return 0;
}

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
