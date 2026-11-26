/*
 * NsCDE FrontPanel / Subpanels actions parser (Phase 4).
 *
 * FrontPanel is FvwmButtons, not FvwmScript:
 *   FrontPanel.actions : Button,Icon,Mouse,Type/Check,Command
 *   Subpanels.actions  : S<n>,{NAME,WIDTH,ENABLED,ENTRY}...
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef NSCDE_ACTIONS_H
#define NSCDE_ACTIONS_H

#define FP_MAX_BUTTONS 64
#define FP_MAX_SUBPANELS 32
#define FP_MAX_ENTRIES 64

struct fp_button {
	char name[64];      /* Btn1, FpExit, ... */
	char icon[256];
	int mouse;          /* 1..3 (left click definition) */
	char command[1024];
	int is_applet;      /* icon == __APPLET__ */
};

struct fp_entry {
	char title[256];
	char icon[256];
	char command[1024];
};

struct fp_subpanel {
	int index;          /* 1..20 */
	char name[256];
	int width;
	int enabled;
	struct fp_entry entries[FP_MAX_ENTRIES];
	int nentries;
};

struct fp_config {
	struct fp_button buttons[FP_MAX_BUTTONS];
	int nbuttons;
	struct fp_subpanel subpanels[FP_MAX_SUBPANELS];
	int nsubpanels;
};

/* Loads both files; missing files are not fatal (zero entries). */
int fp_config_load(struct fp_config *cfg, const char *frontpanel_path,
	const char *subpanels_path);

const struct fp_subpanel *fp_subpanel_by_index(const struct fp_config *cfg,
	int index);

#endif /* NSCDE_ACTIONS_H */
