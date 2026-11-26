/*
 * Shared FvwmScript runtime API (Phase 3).
 *
 * The module frontend (fvwmscript-wl) and the FrontPanel host
 * (nscde-paneld) share one runtime compiled as libfvwmscript-core.
 * Applets are parsed with the vendored fvwm3 grammar, execute their
 * Init block, run PeriodicTasks once per second (fvwm3 semantics) and
 * draw with cairo/Pango.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef FVWMSCRIPT_CORE_H
#define FVWMSCRIPT_CORE_H

#include <cairo/cairo.h>

struct fvwm_applet;

struct fvwm_applet *fvwm_applet_new(const char *path, const char *name,
	const char *args);
void fvwm_applet_free(struct fvwm_applet *applet);

/* Execute the Init block. Returns 0 on success, 1 if the script quit
 * during Init (e.g. WSM without arguments), -1 on invalid state. */
int fvwm_applet_init(struct fvwm_applet *applet);

/* Run PeriodicTasks when at least one second elapsed. Returns 1 when a
 * block was executed (the caller should redraw), 0 otherwise. */
int fvwm_applet_tick(struct fvwm_applet *applet, long now_ms);

void fvwm_applet_draw(struct fvwm_applet *applet, cairo_t *cr, int width,
	int height);

/* Deliver a click in applet-local coordinates. Returns 1 if a widget
 * matched and its signal was dispatched. */
int fvwm_applet_click(struct fvwm_applet *applet, int x, int y);

const char *fvwm_applet_title(struct fvwm_applet *applet);
int fvwm_applet_width(struct fvwm_applet *applet);
int fvwm_applet_height(struct fvwm_applet *applet);

/* Host-supplied theme data (normally from Main.fvwmconf/Colorset). */
void fvwm_applet_set_colorset(struct fvwm_applet *applet, int index,
	unsigned long fg, unsigned long bg, unsigned long hilite,
	unsigned long shadow);
void fvwm_applet_set_default_colorset(struct fvwm_applet *applet,
	int index);
void fvwm_applet_set_default_font(struct fvwm_applet *applet,
	const char *font);
void fvwm_applet_set_image_path(struct fvwm_applet *applet,
	const char *path);

/* Entry point used by the fvwmscript-wl executable. */
int fvwm_module_main(int argc, char **argv);

#endif /* FVWMSCRIPT_CORE_H */
