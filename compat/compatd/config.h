/*
 * compatd config: reads the vendored NsCDE fvwmconf data and synthesizes
 * the config stream an FvwmScript module expects from FVWM.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef NSCDE_COMPATD_CONFIG_H
#define NSCDE_COMPATD_CONFIG_H

#include <stddef.h>

#define COMPAT_MAX_COLORSETS 256

struct compat_colorset {
	int defined;
	unsigned long fg;
	unsigned long bg;
	unsigned long hilite;
	unsigned long shadow;
	unsigned long fgsh;
};

struct compat_info_entry {
	char *key;
	char *value;
};

struct compat_config {
	char vendor_root[4096];
	char image_path[8192];
	char script_path[4096];
	char default_font[512];
	char default_cursor[128];
	int default_colorset;
	struct compat_colorset colorsets[COMPAT_MAX_COLORSETS];
	struct compat_info_entry *info;
	size_t ninfo;
	/* Collected "*FrontPanel:" lines (FvwmButtons configuration). */
	char **panel_lines;
	size_t npanel_lines;
	size_t cap_panel_lines;
};

/* Load configuration from <vendor_root>/nscde/data. Returns 0 on success. */
int config_load(struct compat_config *cfg, const char *vendor_root);

/* Load an extra fvwm configuration file (Test/PipeRead/InfoStoreAdd are
 * executed); used to expand FrontPanel.fvwm3.fvwmconf. */
int config_load_extra(struct compat_config *cfg, const char *path);

/* Collected "*FrontPanel:" lines after loading (caller must not free). */
size_t config_panel_lines(const struct compat_config *cfg,
	const char ***lines);

/* InfoStore lookup; returns NULL when missing. */
const char *config_info_get(const struct compat_config *cfg, const char *key);

/* InfoStoreAdd / InfoStoreRemove from script Do{} commands. */
void config_info_set(struct compat_config *cfg, const char *key,
	const char *value);
void config_info_remove(struct compat_config *cfg, const char *key);

/*
 * Expand fvwm-style "$[name]" and "$[infostore.name]" references.
 * Unknown variables expand to an empty string.
 */
void config_expand(const struct compat_config *cfg, const char *in, char *out,
	size_t outsz);

/*
 * Emit the FVWM config dump for a module, matching what
 * CMD_Send_ConfigInfo() would write: ImagePath, Colorsets, ClickTime,
 * desktop geometry, matched "*FvwmScript" lines, then END_CONFIG_INFO.
 */
int config_emit_dump(const struct compat_config *cfg, int fd);

/* Parse a "Colorset N ..." command line (also used for live updates). */
int config_parse_colorset(struct compat_config *cfg, const char *line);

/* Serialize a colorset in fvwm's DumpColorset() format. */
void config_format_colorset(const struct compat_colorset *cs, int index,
	char *out, size_t outsz);

#endif /* NSCDE_COMPATD_CONFIG_H */
