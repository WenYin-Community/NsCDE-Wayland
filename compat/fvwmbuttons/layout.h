/*
 * FvwmButtons layout engine (vendored fvwm3 code + platform shims).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef NSCDE_FB_LAYOUT_H

#include <cairo/cairo.h>
#define NSCDE_FB_LAYOUT_H

struct fb_node {
	int x, y, w, h;      /* pixels, relative to the panel content */
	int colorset;        /* -1 when unset */
	int frame;           /* signed frame width */
	int is_container;
	int is_swallow;
	char id[64];
	char icon[256];
	struct fb_node *children;
	int nchildren;
};

/*
 * Parse the collected "*FrontPanel" configuration lines with the
 * original fvwm3 FvwmButtons layout code and build a node tree. The
 * returned root node is a synthetic container with the panel size.
 */
int fb_layout_build(const char *const *lines, int nlines, int screen_w,
	int screen_h, struct fb_node **out);
void fb_layout_free(struct fb_node *node);

int fb_layout_run(const char *const *lines, int nlines, int screen_w,
	int screen_h);

/* Fill the FvwmButtons color table (Pixel values, 0xRRGGBB). */
void fb_set_colorset(int index, unsigned long fg, unsigned long bg,
	unsigned long hilite, unsigned long shadow);

/* Render the ported button tree into a cairo target using the original
 * draw.c logic. origin_x/origin_y offset the panel content. */
void fb_render(cairo_t *cr, int origin_x, int origin_y);

/* Draw an image file (PNG/XPM via gdk-pixbuf) scaled into the given
 * rectangle. Returns 0 on success. */
int fb_draw_picture(cairo_t *cr, const char *path, int x, int y, int w,
	int h);

/* Load an image file scaled to w x h as a cairo surface (caller owns
 * it). Returns NULL when the file cannot be loaded. */
cairo_surface_t *fb_load_picture(const char *path, int w, int h);

#endif /* NSCDE_FB_LAYOUT_H */
