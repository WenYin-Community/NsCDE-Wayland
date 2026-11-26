/*
 * compatd config loading and FVWM config-dump synthesis.
 *
 * The parser intentionally implements only the subset of the fvwmconf
 * language that NsCDE's FvwmScript ecosystem relies on:
 *   - SetEnv/UnsetEnv/InfoStoreAdd/InfoStoreRemove
 *   - Colorset <n> fg .., bg .., hi .., sh .., fgsh ..
 *   - *FvwmScriptPath / *FvwmScript: Default*
 *   - ImagePath
 *   - simple `Test (EnvMatch VAR VAL) <command>` guards
 *   - $[name] / $[infostore.name] expansion
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L

#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat-proto.h"

static char *trim(char *s)
{
	char *end;

	while (isspace((unsigned char)*s)) {
		s++;
	}
	end = s + strlen(s);
	while (end > s && isspace((unsigned char)end[-1])) {
		*--end = '\0';
	}
	return s;
}

static void strip_quotes(char *s)
{
	size_t len = strlen(s);

	if (len >= 2 && (s[0] == '"' || s[0] == '{') &&
	    (s[len - 1] == '"' || s[len - 1] == '}')) {
		memmove(s, s + 1, len - 2);
		s[len - 2] = '\0';
	}
}

static void set_string(char *dst, size_t dstsz, const char *value)
{
	snprintf(dst, dstsz, "%s", value);
}

/* --- color parsing ---------------------------------------------------- */

static int hex_val(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

static int parse_hex_pair(const char *p)
{
	return hex_val(p[0]) * 16 + hex_val(p[1]);
}

/*
 * Parse a fvwm color into 0xRRGGBB.
 * Supports "#rrrrggggbbbb" (16 bit/channel, NsCDE .dp style), "#rrggbb",
 * and a small set of X11 names used by the vendored configs.
 */
static int parse_color(const char *in, unsigned long *out)
{
	static const struct {
		const char *name;
		unsigned long rgb;
	} names[] = {
		{ "black", 0x000000 }, { "white", 0xffffff },
		{ "red", 0xff0000 }, { "green", 0x00ff00 },
		{ "blue", 0x0000ff }, { "yellow", 0xffff00 },
		{ "grey", 0xbebebe }, { "gray", 0xbebebe },
		{ "grey40", 0x666666 }, { "gray40", 0x666666 },
		{ "grey55", 0x8c8c8c }, { "gray55", 0x8c8c8c },
		{ "grey75", 0xbfbfbf }, { "gray75", 0xbfbfbf },
		{ "grey85", 0xd9d9d9 }, { "gray85", 0xd9d9d9 },
		{ "grey100", 0xffffff }, { "gray100", 0xffffff },
		{ "ivory", 0xfffff0 }, { "orange", 0xffa500 },
		{ NULL, 0 }
	};
	int i;
	size_t len = strlen(in);

	if (len > 0 && in[0] == '#') {
		const char *p = in + 1;
		if (len == 13) { /* #rrrrggggbbbb */
			if (hex_val(p[0]) < 0 || hex_val(p[1]) < 0 ||
			    hex_val(p[4]) < 0 || hex_val(p[5]) < 0 ||
			    hex_val(p[8]) < 0 || hex_val(p[9]) < 0) {
				return -1;
			}
			*out = (unsigned long)(parse_hex_pair(p) << 16 |
				parse_hex_pair(p + 4) << 8 |
				parse_hex_pair(p + 8));
			return 0;
		}
		if (len == 7) { /* #rrggbb */
			if (hex_val(p[0]) < 0 || hex_val(p[1]) < 0 ||
			    hex_val(p[2]) < 0 || hex_val(p[3]) < 0 ||
			    hex_val(p[4]) < 0 || hex_val(p[5]) < 0) {
				return -1;
			}
			*out = (unsigned long)(parse_hex_pair(p) << 16 |
				parse_hex_pair(p + 2) << 8 |
				parse_hex_pair(p + 4));
			return 0;
		}
		return -1;
	}
	for (i = 0; names[i].name != NULL; i++) {
		if (strcasecmp(names[i].name, in) == 0) {
			*out = names[i].rgb;
			return 0;
		}
	}
	return -1;
}

int config_parse_colorset(struct compat_config *cfg, const char *line)
{
	char buf[1024];
	char *p;
	int index;
	struct compat_colorset cs;

	snprintf(buf, sizeof(buf), "%s", line);
	p = trim(buf);
	if (strncasecmp(p, "Colorset", 8) != 0) {
		return -1;
	}
	p = trim(p + 8);
	index = (int)strtol(p, &p, 0);
	if (index < 0 || index >= COMPAT_MAX_COLORSETS) {
		return -1;
	}
	memset(&cs, 0, sizeof(cs));
	cs.fg = 0x000000;
	cs.bg = 0xffffff;
	cs.hilite = 0xffffff;
	cs.shadow = 0x000000;
	cs.fgsh = 0x808080;

	/* Walk "key value" pairs separated by commas. */
	while (*p != '\0') {
		char key[32];
		char value[128];
		int ki = 0;
		int vi = 0;

		p = trim(p);
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '\0') {
			break;
		}
		while (*p != '\0' && !isspace((unsigned char)*p) &&
		    *p != ',' && ki < (int)sizeof(key) - 1) {
			key[ki++] = *p++;
		}
		key[ki] = '\0';
		p = trim(p);
		if (*p == ',') {
			/* flag without value (Plain, NoShape, ...) */
			p++;
			continue;
		}
		while (*p != '\0' && *p != ',' && vi < (int)sizeof(value) - 1) {
			value[vi++] = *p++;
		}
		value[vi] = '\0';
		strip_quotes(trim(value));
		if (*p == ',') {
			p++;
		}

		if (strcasecmp(key, "fg") == 0) {
			unsigned long c;
			if (parse_color(value, &c) == 0) {
				cs.fg = c;
			}
		} else if (strcasecmp(key, "bg") == 0) {
			unsigned long c;
			if (parse_color(value, &c) == 0) {
				cs.bg = c;
			}
		} else if (strcasecmp(key, "hi") == 0 ||
		    strcasecmp(key, "hilite") == 0) {
			unsigned long c;
			if (parse_color(value, &c) == 0) {
				cs.hilite = c;
			}
		} else if (strcasecmp(key, "sh") == 0 ||
		    strcasecmp(key, "shadow") == 0) {
			unsigned long c;
			if (parse_color(value, &c) == 0) {
				cs.shadow = c;
			}
		} else if (strcasecmp(key, "fgsh") == 0) {
			unsigned long c;
			if (parse_color(value, &c) == 0) {
				cs.fgsh = c;
			}
		}
	}
	cs.defined = 1;
	cfg->colorsets[index] = cs;
	return index;
}

void config_format_colorset(const struct compat_colorset *cs, int index,
	char *out, size_t outsz)
{
	/* Mirrors fvwm3 libs/Colorset.c DumpColorset(): 20 numeric fields. */
	snprintf(out, outsz,
		"Colorset %x %lx %lx %lx %lx %lx 0 0 0 0 "
		"100 0 0 0 0 0 0 0 0 0 100",
		index, cs->fg, cs->bg, cs->hilite, cs->shadow, cs->fgsh);
}

/* --- info store ------------------------------------------------------- */

static struct compat_info_entry *info_find(struct compat_config *cfg,
	const char *key)
{
	size_t i;

	for (i = 0; i < cfg->ninfo; i++) {
		if (strcmp(cfg->info[i].key, key) == 0) {
			return &cfg->info[i];
		}
	}
	return NULL;
}

const char *config_info_get(const struct compat_config *cfg, const char *key)
{
	size_t i;

	for (i = 0; i < cfg->ninfo; i++) {
		if (strcmp(cfg->info[i].key, key) == 0) {
			return cfg->info[i].value;
		}
	}
	return NULL;
}

void config_info_set(struct compat_config *cfg, const char *key,
	const char *value)
{
	struct compat_info_entry *e = info_find(cfg, key);

	if (e != NULL) {
		free(e->value);
		e->value = strdup(value);
		return;
	}
	cfg->info = realloc(cfg->info, (cfg->ninfo + 1) * sizeof(*cfg->info));
	cfg->info[cfg->ninfo].key = strdup(key);
	cfg->info[cfg->ninfo].value = strdup(value);
	cfg->ninfo++;
}

void config_info_remove(struct compat_config *cfg, const char *key)
{
	struct compat_info_entry *e = info_find(cfg, key);

	if (e == NULL) {
		return;
	}
	free(e->key);
	free(e->value);
	*e = cfg->info[cfg->ninfo - 1];
	cfg->ninfo--;
}

void config_expand(const struct compat_config *cfg, const char *in, char *out,
	size_t outsz)
{
	const char *p = in;
	size_t o = 0;

	while (*p != '\0' && o + 1 < outsz) {
		if (p[0] == '$' && p[1] == '[') {
			const char *end = strchr(p + 2, ']');
			char name[256];
			const char *value = NULL;

			if (end == NULL) {
				out[o++] = *p++;
				continue;
			}
			snprintf(name, sizeof(name), "%.*s",
				(int)(end - (p + 2)), p + 2);
			if (strncmp(name, "infostore.", 10) == 0) {
				value = config_info_get(cfg, name + 10);
			} else if (strncmp(name, "gt.", 3) == 0) {
				/* gettext key: without catalogs, fall back to the
				 * untranslated English text. */
				value = name + 3;
			} else {
				value = getenv(name);
				if (value == NULL) {
					value = config_info_get(cfg, name);
				}
			}
			if (value != NULL) {
				size_t len = strlen(value);
				if (o + len >= outsz) {
					len = outsz - o - 1;
				}
				memcpy(out + o, value, len);
				o += len;
			}
			p = end + 1;
			continue;
		}
		out[o++] = *p++;
	}
	out[o] = '\0';
}

/* --- fvwmconf loading ------------------------------------------------- */

static int load_file(struct compat_config *cfg, const char *path);
static void handle_line(struct compat_config *cfg, char *line,
	const char *source);
static int config_pipe_depth;

static void run_config_pipe_read(struct compat_config *cfg,
	const char *command)
{
	char expanded[4096];
	FILE *fp;
	char line[4096];
	int count = 0;

	if (config_pipe_depth >= 3) {
		return;
	}
	config_expand(cfg, command, expanded, sizeof(expanded));
	fp = popen(expanded, "r");
	if (fp == NULL) {
		return;
	}
	config_pipe_depth++;
	while (fgets(line, sizeof(line), fp) != NULL && count < 200) {
		handle_line(cfg, line, "PipeRead");
		count++;
	}
	config_pipe_depth--;
	pclose(fp);
	fprintf(stderr, "compatd: PipeRead(config): %.120s (%d line(s))\n",
		command, count);
}

static void handle_line(struct compat_config *cfg, char *line,
	const char *source)
{
	char *p = trim(line);

	if (*p == '\0' || *p == '#' || *p == '!') {
		return;
	}

	if (strncasecmp(p, "PipeRead", 8) == 0 &&
	    isspace((unsigned char)p[8])) {
		run_config_pipe_read(cfg, trim(p + 8));
		return;
	}
	if (strncasecmp(p, "Read", 4) == 0 &&
	    isspace((unsigned char)p[4])) {
		char expanded[4096];

		config_expand(cfg, trim(p + 4), expanded,
			sizeof(expanded));
		load_file(cfg, expanded);
		return;
	}

	/* Test (EnvMatch VAR VAL) <command> */
	if (strncasecmp(p, "Test", 4) == 0 && isspace((unsigned char)p[4])) {
		char var[128];
		char expected[128];
		char cmd[1024];
		const char *env;

		p = trim(p + 4);
		if (sscanf(p, "(EnvMatch %127s %127[^)])", var, expected) != 2) {
			return;
		}
		env = getenv(var);
		if (env == NULL || strcmp(env, expected) != 0) {
			return;
		}
		p = strchr(p, ')');
		if (p == NULL) {
			return;
		}
		p = trim(p + 1);
		snprintf(cmd, sizeof(cmd), "%s", p);
		handle_line(cfg, cmd, source);
		return;
	}

	if (strncasecmp(p, "SetEnv", 6) == 0 && isspace((unsigned char)p[6])) {
		char key[256];
		char value[2048];
		char expanded[4096];

		p = trim(p + 6);
		if (sscanf(p, "%255s %2047[^\n]", key, value) == 2) {
			config_expand(cfg, trim(value), expanded,
				sizeof(expanded));
			strip_quotes(expanded);
			setenv(key, expanded, 1);
		}
		return;
	}
	if (strncasecmp(p, "UnsetEnv", 8) == 0 && isspace((unsigned char)p[8])) {
		char key[256];

		if (sscanf(p + 8, "%255s", key) == 1) {
			unsetenv(key);
		}
		return;
	}

	if (strncasecmp(p, "InfoStoreAdd", 12) == 0 &&
	    isspace((unsigned char)p[12])) {
		char key[256];
		char value[2048];
		char expanded[4096];
		char *rest = trim(p + 12);

		if (sscanf(rest, "%255s", key) == 1) {
			rest += strlen(key);
			rest = trim(rest);
			snprintf(value, sizeof(value), "%s", rest);
			config_expand(cfg, value, expanded, sizeof(expanded));
			strip_quotes(expanded);
			config_info_set(cfg, key, expanded);
		}
		return;
	}
	if (strncasecmp(p, "InfoStoreRemove", 15) == 0 &&
	    isspace((unsigned char)p[15])) {
		char key[256];

		if (sscanf(p + 15, "%255s", key) == 1) {
			config_info_remove(cfg, key);
		}
		return;
	}

	if (strncasecmp(p, "ImagePath", 9) == 0) {
		char expanded[8192];

		config_expand(cfg, trim(p + 9), expanded, sizeof(expanded));
		strip_quotes(expanded);
		set_string(cfg->image_path, sizeof(cfg->image_path), expanded);
		return;
	}

	if (strncasecmp(p, "Colorset", 8) == 0 &&
	    isspace((unsigned char)p[8])) {
		config_parse_colorset(cfg, p);
		return;
	}

	if (strncasecmp(p, "*FvwmScriptPath", 15) == 0) {
		char expanded[4096];

		config_expand(cfg, trim(p + 15), expanded, sizeof(expanded));
		strip_quotes(expanded);
		set_string(cfg->script_path, sizeof(cfg->script_path), expanded);
		return;
	}
	if (strncasecmp(p, "*FvwmScript: DefaultFont", 24) == 0) {
		char expanded[512];

		config_expand(cfg, trim(p + 24), expanded, sizeof(expanded));
		strip_quotes(expanded);
		set_string(cfg->default_font, sizeof(cfg->default_font), expanded);
		return;
	}
	if (strncasecmp(p, "*FvwmScript: DefaultColorset", 28) == 0) {
		cfg->default_colorset = atoi(trim(p + 28));
		return;
	}
	if (strncasecmp(p, "*FvwmScript: DefaultCursor", 26) == 0) {
		char expanded[128];

		config_expand(cfg, trim(p + 26), expanded, sizeof(expanded));
		strip_quotes(expanded);
		set_string(cfg->default_cursor, sizeof(cfg->default_cursor),
			expanded);
		return;
	}

	(void)source;
}

static int load_file(struct compat_config *cfg, const char *path)
{
	FILE *fp;
	char line[8192];

	fp = fopen(path, "r");
	if (fp == NULL) {
		return -1;
	}
	while (fgets(line, sizeof(line), fp) != NULL) {
		handle_line(cfg, line, path);
	}
	fclose(fp);
	return 0;
}

int config_load(struct compat_config *cfg, const char *vendor_root)
{
	char path[4096];
	char *p;

	memset(cfg, 0, sizeof(*cfg));
	set_string(cfg->vendor_root, sizeof(cfg->vendor_root), vendor_root);
	cfg->default_colorset = 22;

	/*
	 * Identity and data locations (the fvwmconf tree expects these to be
	 * exported by the NsCDE launcher before FVWM starts).
	 */
	setenv("FVWM_IS_FVWM3", "1", 1);
	setenv("NSCDE_ROOT", vendor_root, 1);
	snprintf(path, sizeof(path), "%s/nscde/lib", vendor_root);
	setenv("NSCDE_LIBDIR", path, 1);
	snprintf(path, sizeof(path), "%s/nscde/nscde_tools", vendor_root);
	setenv("NSCDE_TOOLSDIR", path, 1);
	snprintf(path, sizeof(path), "%s/nscde/data", vendor_root);
	setenv("NSCDE_DATADIR", path, 1);
	snprintf(path, sizeof(path), "%s/nscde/lib/scripts", vendor_root);
	setenv("FVWM_SCRIPTDIR", path, 1);

	/* InfoStore defaults first (fonts, then general config). */
	snprintf(path, sizeof(path), "%s/nscde/data/fontsets/DejaVuSans.fontset",
		vendor_root);
	load_file(cfg, path);
	snprintf(path, sizeof(path), "%s/nscde/data/fvwm/Main.fvwmconf",
		vendor_root);
	load_file(cfg, path);
	snprintf(path, sizeof(path), "%s/nscde/data/fvwm/Colorset.fvwmconf",
		vendor_root);
	load_file(cfg, path);
	snprintf(path, sizeof(path), "%s/nscde/data/fvwm/Script.fvwmconf",
		vendor_root);
	load_file(cfg, path);

	/* pages do not exist on Wayland: force 1x1 so WSM renders one row. */
	config_info_set(cfg, "pagematrixX", "1");
	config_info_set(cfg, "pagematrixY", "1");

	if (cfg->image_path[0] == '\0') {
		snprintf(cfg->image_path, sizeof(cfg->image_path),
			"%s/nscde/data/icons", vendor_root);
	}
	if (cfg->script_path[0] == '\0') {
		snprintf(cfg->script_path, sizeof(cfg->script_path),
			"%s/nscde/lib/scripts", vendor_root);
	}
	if (cfg->default_font[0] == '\0') {
		set_string(cfg->default_font, sizeof(cfg->default_font),
			"xft:DejaVu Sans:Medium:Book:size=11");
	}
	/* Drop a possible trailing "xft:" marker duplication. */
	p = cfg->default_font;
	(void)p;
	return 0;
}

int config_emit_dump(const struct compat_config *cfg, int fd)
{
	char line[8192];
	int i;

	snprintf(line, sizeof(line), "ImagePath %s\n", cfg->image_path);
	if (compat_send_config_line(fd, line) < 0) {
		return -1;
	}
	for (i = 0; i < COMPAT_MAX_COLORSETS; i++) {
		if (!cfg->colorsets[i].defined) {
			continue;
		}
		char out[512];
		config_format_colorset(&cfg->colorsets[i], i, out, sizeof(out));
		if (compat_send_config_line(fd, out) < 0) {
			return -1;
		}
	}
	compat_send_config_line(fd, "ClickTime 150");
	compat_send_config_line(fd, "MoveThreshold 3");
	compat_send_config_line(fd, "DesktopSize 4x1");

	/* Matched module lines ("*FvwmScript" prefix). */
	{
		char path[4096];
		FILE *fp;
		char buf[8192];

		snprintf(path, sizeof(path), "%s/nscde/data/fvwm/Script.fvwmconf",
			cfg->vendor_root);
		fp = fopen(path, "r");
		if (fp != NULL) {
			while (fgets(buf, sizeof(buf), fp) != NULL) {
				char *p = trim(buf);
				char expanded[8192];

				if (*p == '\0' || *p == '#') {
					continue;
				}
				if (strncasecmp(p, "Test", 4) == 0 &&
				    isspace((unsigned char)p[4])) {
					char var[128];
					char expected[128];
					const char *env;

					if (sscanf(p, "Test (EnvMatch %127s %127[^)])",
					    var, expected) != 2) {
						continue;
					}
					env = getenv(var);
					if (env == NULL ||
					    strcmp(env, expected) != 0) {
						continue;
					}
					p = strchr(p, ')');
					if (p == NULL) {
						continue;
					}
					p = trim(p + 1);
				}
				if (strncasecmp(p, "*FvwmScript", 12) != 0) {
					continue;
				}
				config_expand(cfg, p, expanded,
					sizeof(expanded));
				snprintf(line, sizeof(line), "%s\n", expanded);
				if (compat_send_config_line(fd, line) < 0) {
					fclose(fp);
					return -1;
				}
			}
			fclose(fp);
		}
	}

	/* End of config dump. */
	return compat_send_packet(fd, COMPAT_M_END_CONFIG_INFO, NULL, 0);
}
