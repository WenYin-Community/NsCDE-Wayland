/*
 * NsCDE FrontPanel / Subpanels actions parser (Phase 4).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _GNU_SOURCE

#include "actions.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *trim(char *s)
{
	char *end;

	while (isspace((unsigned char)*s)) {
		s++;
	}
	end = s + strlen(s);
	while (end > s && isspace((unsigned char)end[-1])) {
		end--;
	}
	*end = '\0';
	return s;
}

/*
 * Split on commas outside double quotes, honouring backslash escapes.
 * Up to max fields; the last field keeps any remaining commas.
 */
static int split_fields(char *line, char **fields, int max)
{
	int n = 0;
	int quoted = 0;
	char *p = line;
	char *start = line;

	while (*p != '\0' && n < max) {
		if (*p == '\\' && p[1] != '\0') {
			p += 2;
			continue;
		}
		if (*p == '"') {
			quoted = !quoted;
			p++;
			continue;
		}
		if (*p == ',' && !quoted && n < max - 1) {
			*p = '\0';
			fields[n++] = start;
			start = p + 1;
		}
		p++;
	}
	fields[n++] = start;
	return n;
}

static void unquote(char *s)
{
	size_t len = strlen(s);

	if (len >= 2 && s[0] == '"' && s[len - 1] == '"') {
		s[len - 1] = '\0';
		memmove(s, s + 1, len - 1);
	}
}

static int parse_mouse(const char *s)
{
	if (strcasecmp(s, "M1") == 0) {
		return 1;
	}
	if (strcasecmp(s, "M2") == 0) {
		return 2;
	}
	if (strcasecmp(s, "M3") == 0) {
		return 3;
	}
	return 1;
}

static int copy_command(char *dst, size_t dstsz, const char *src)
{
	snprintf(dst, dstsz, "%s", src != NULL ? src : "");
	unquote(dst);
	trim(dst);
	return 0;
}

static struct fp_button *find_button(struct fp_config *cfg, const char *name)
{
	int i;

	for (i = 0; i < cfg->nbuttons; i++) {
		if (strcmp(cfg->buttons[i].name, name) == 0) {
			return &cfg->buttons[i];
		}
	}
	return NULL;
}

static void parse_frontpanel_line(struct fp_config *cfg, char *line)
{
	char *fields[6];
	int nfields;
	struct fp_button *b;
	char *name;
	char *icon;
	char *mouse;
	char *type;
	char *command;
	int mouse_btn;

	nfields = split_fields(line, fields, 6);
	if (nfields < 4) {
		return;
	}
	name = trim(fields[0]);
	icon = trim(fields[1]);
	mouse = trim(fields[2]);
	type = trim(fields[3]);
	command = nfields >= 5 ? fields[4] : type;
	if (*name == '\0' || strchr(name, ' ') != NULL) {
		return;
	}
	mouse_btn = parse_mouse(mouse);
	b = find_button(cfg, name);
	if (b == NULL) {
		if (cfg->nbuttons >= FP_MAX_BUTTONS) {
			return;
		}
		b = &cfg->buttons[cfg->nbuttons++];
		memset(b, 0, sizeof(*b));
		snprintf(b->name, sizeof(b->name), "%s", name);
		snprintf(b->icon, sizeof(b->icon), "%s", icon);
		unquote(b->icon);
		b->mouse = mouse_btn;
		b->is_applet = strcmp(b->icon, "__APPLET__") == 0;
		copy_command(b->command, sizeof(b->command), command);
		return;
	}
	/* Later rows for the same button: keep the left-click definition. */
	if (mouse_btn != 1) {
		return;
	}
	snprintf(b->icon, sizeof(b->icon), "%s", icon);
	unquote(b->icon);
	b->mouse = 1;
	b->is_applet = strcmp(b->icon, "__APPLET__") == 0;
	copy_command(b->command, sizeof(b->command), command);
}

static struct fp_subpanel *subpanel_for(struct fp_config *cfg, int index)
{
	int i;
	struct fp_subpanel *sp;

	for (i = 0; i < cfg->nsubpanels; i++) {
		if (cfg->subpanels[i].index == index) {
			return &cfg->subpanels[i];
		}
	}
	if (cfg->nsubpanels >= FP_MAX_SUBPANELS) {
		return NULL;
	}
	sp = &cfg->subpanels[cfg->nsubpanels++];
	memset(sp, 0, sizeof(*sp));
	sp->index = index;
	sp->width = 194;
	return sp;
}

static int subpanel_index(const char *key)
{
	if (key[0] != 'S' && key[0] != 's') {
		return -1;
	}
	return atoi(key + 1);
}

static void parse_subpanel_line(struct fp_config *cfg, char *line)
{
	char *fields[8];
	int nfields;
	int index;
	struct fp_subpanel *sp;
	char *key;

	nfields = split_fields(line, fields, 8);
	if (nfields < 3) {
		return;
	}
	index = subpanel_index(trim(fields[0]));
	if (index <= 0) {
		return;
	}
	sp = subpanel_for(cfg, index);
	if (sp == NULL) {
		return;
	}
	key = trim(fields[1]);
	if (strcasecmp(key, "NAME") == 0) {
		snprintf(sp->name, sizeof(sp->name), "%s", trim(fields[2]));
	} else if (strcasecmp(key, "WIDTH") == 0) {
		int width = atoi(trim(fields[2]));

		if (width > 0) {
			sp->width = width;
		}
	} else if (strcasecmp(key, "ENABLED") == 0) {
		sp->enabled = atoi(trim(fields[2])) != 0;
	} else if (strcasecmp(key, "ENTRY") == 0 && nfields >= 6) {
		struct fp_entry *e;

		if (sp->nentries >= FP_MAX_ENTRIES) {
			return;
		}
		e = &sp->entries[sp->nentries++];
		memset(e, 0, sizeof(*e));
		snprintf(e->title, sizeof(e->title), "%s",
			trim(fields[2]));
		snprintf(e->icon, sizeof(e->icon), "%s", trim(fields[4]));
		unquote(e->icon);
		copy_command(e->command, sizeof(e->command), fields[5]);
	}
}

static void load_file(struct fp_config *cfg, const char *path, int frontpanel)
{
	FILE *fp;
	char line[4096];

	if (path == NULL) {
		return;
	}
	fp = fopen(path, "r");
	if (fp == NULL) {
		fprintf(stderr, "nscde-paneld: actions: cannot read %s\n",
			path);
		return;
	}
	while (fgets(line, sizeof(line), fp) != NULL) {
		char *p = trim(line);

		if (*p == '\0' || *p == '#' || *p == '!') {
			continue;
		}
		if (frontpanel) {
			parse_frontpanel_line(cfg, p);
		} else {
			parse_subpanel_line(cfg, p);
		}
	}
	fclose(fp);
}

int fp_config_load(struct fp_config *cfg, const char *frontpanel_path,
	const char *subpanels_path)
{
	if (cfg == NULL) {
		return -1;
	}
	memset(cfg, 0, sizeof(*cfg));
	load_file(cfg, frontpanel_path, 1);
	load_file(cfg, subpanels_path, 0);
	return 0;
}

const struct fp_subpanel *fp_subpanel_by_index(const struct fp_config *cfg,
	int index)
{
	int i;

	if (cfg == NULL) {
		return NULL;
	}
	for (i = 0; i < cfg->nsubpanels; i++) {
		if (cfg->subpanels[i].index == index) {
			return &cfg->subpanels[i];
		}
	}
	return NULL;
}
