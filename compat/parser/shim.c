/*
 * Minimal implementations of the few libfvwm symbols the vendored
 * FvwmScript parser needs. The Wayland compatibility layer replaces the
 * rest of libfvwm at runtime.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <ctype.h>
#include <libintl.h>
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libs/Colorset.h"
#include "libs/FGettext.h"
#include "libs/fvwmlib.h"
#include "libs/log.h"

/*
 * libs/FGettext.h defines gettext()/bindtextdomain() as identity macros
 * when the vendored tree is built without NLS. The compatibility layer
 * does support catalogs (UseGettext), so undo those macros and use the
 * libc implementation below.
 */
#undef gettext
#undef dgettext
#undef dcgettext
#undef ngettext
#undef dngettext
#undef dcngettext
#undef textdomain
#undef bindtextdomain
#undef bind_textdomain_codeset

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

static char *fg_dir;
static char *fg_domain;
static int fg_locale_done;

/* Rotating buffers keep parser-held pointers (WindowLocaleTitle) valid
 * while avoiding leaks in long-running applets. */
#define FG_SLOTS 64
#define FG_SLOT_SIZE 1024
static char fg_slots[FG_SLOTS][FG_SLOT_SIZE];
static int fg_slot_next;

static void fg_setlocale(void)
{
	if (!fg_locale_done) {
		setlocale(LC_ALL, "");
		fg_locale_done = 1;
	}
}

static void fg_expand_env(const char *in, char *out, size_t outsz)
{
	size_t used = 0;
	const char *p = in;

	while (*p != '\0' && used + 1 < outsz) {
		if (*p == '$') {
			char name[64];
			size_t n = 0;
			const char *q = p + 1;
			const char *value;

			if (*q == '{') {
				q++;
			}
			while ((isalnum((unsigned char)*q) || *q == '_') &&
			    n < sizeof(name) - 1) {
				name[n++] = *q++;
			}
			name[n] = '\0';
			if (*q == '}') {
				q++;
			}
			value = getenv(name);
			if (value != NULL) {
				while (*value != '\0' && used + 1 < outsz) {
					out[used++] = *value++;
				}
			}
			p = q;
		} else {
			out[used++] = *p++;
		}
	}
	out[used] = '\0';
}

void FGettextInit(const char *domain, const char *dir, const char *module)
{
	(void)module;
	fg_setlocale();
	if (dir != NULL) {
		free(fg_dir);
		fg_dir = strdup(dir);
	}
	if (domain != NULL) {
		free(fg_domain);
		fg_domain = strdup(domain);
	}
}

void FGettextSetLocalePath(const char *path)
{
	char buf[4096];
	char *dir;
	char *domain = NULL;
	char *semi;
	char *end;

	if (path == NULL) {
		return;
	}
	fg_setlocale();
	fg_expand_env(path, buf, sizeof(buf));
	dir = buf;
	while (*dir == '{' || isspace((unsigned char)*dir)) {
		dir++;
	}
	semi = strchr(dir, ';');
	if (semi != NULL) {
		*semi = '\0';
		domain = semi + 1;
		end = domain + strlen(domain);
		while (end > domain &&
		    (isspace((unsigned char)end[-1]) || end[-1] == '}')) {
			end--;
		}
		*end = '\0';
	}
	if (*dir != '\0') {
		free(fg_dir);
		fg_dir = strdup(dir);
	}
	if (domain != NULL && *domain != '\0') {
		free(fg_domain);
		fg_domain = strdup(domain);
	}
}

const char *FGettext(char *str)
{
	const char *trans;
	char *slot;

	if (str == NULL) {
		return NULL;
	}
	if (fg_dir == NULL || fg_domain == NULL) {
		trans = str;
	} else {
		bindtextdomain(fg_domain, fg_dir);
		bind_textdomain_codeset(fg_domain, "UTF-8");
		trans = dgettext(fg_domain, str);
	}
	slot = fg_slots[fg_slot_next++ % FG_SLOTS];
	snprintf(slot, FG_SLOT_SIZE, "%s", trans);
	return slot;
}

char *FGettextCopy(char *str)
{
	const char *trans = FGettext(str);

	return trans == NULL ? NULL : strdup(trans);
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
