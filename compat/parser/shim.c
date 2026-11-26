/*
 * Minimal implementations of the few libfvwm symbols the vendored
 * FvwmScript parser needs. The Wayland compatibility layer replaces the
 * rest of libfvwm at runtime.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libs/Colorset.h"
#include "libs/FGettext.h"
#include "libs/fvwmlib.h"
#include "libs/log.h"

/* Set by compat_parse_script() before yyparse(). */
char *ScriptName = NULL;

void *fxcalloc(size_t nmemb, size_t size)
{
	return calloc(nmemb, size);
}

void *fxmalloc(size_t size)
{
	return malloc(size);
}

void *fxrealloc(void *ptr, size_t nmemb, size_t size)
{
	return realloc(ptr, nmemb * size);
}

char *fxstrdup(const char *str)
{
	return str == NULL ? NULL : strdup(str);
}

void FGettextInit(const char *domain, const char *dir, const char *module)
{
	(void)domain;
	(void)dir;
	(void)module;
}

void FGettextSetLocalePath(const char *path)
{
	(void)path;
}

/* Without catalogs, fall back to the untranslated text. */
const char *FGettext(char *str)
{
	return str;
}

char *FGettextCopy(char *str)
{
	return str == NULL ? NULL : strdup(str);
}

void fvwm_debug(const char *func, const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "compat-parser: %s: ", func != NULL ? func : "?");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

/* The parser only records colorset numbers; the color table is provided
 * by the Wayland runtime (config dump / Colorset.fvwmconf). */
void AllocColorset(int n)
{
	(void)n;
}
