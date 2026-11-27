/*
 * FvwmButtons layout engine (vendored fvwm3 code + platform shims).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef NSCDE_FB_LAYOUT_H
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

#endif /* NSCDE_FB_LAYOUT_H */
