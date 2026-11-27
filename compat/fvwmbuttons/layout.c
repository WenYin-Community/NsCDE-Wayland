/*
 * FvwmButtons layout entry: runs the original fvwm3 parse/container code
 * (vendored in compat/vendor/fvwm3/FvwmButtons) against configuration
 * lines collected by the compatd config engine, then prints the button
 * tree. No X11 window is created.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libs/fvwmlib.h"
#include "FvwmButtons.h"
#include "parse.h"
#include "draw.h"
#include "layout.h"

extern int screen, dpw, dph;
extern int Width, Height;
extern void RecursiveLoadData(button_info *, int *, int *);
extern void fb_set_draw_target(cairo_t *cr, int origin_x, int origin_y);
extern colorset_t *Colorset;
extern int nColorsets;
extern void fb_set_config_lines(char **lines, int n);

/*
 * SetButtonSize: verbatim from fvwm3 FvwmButtons.c (layout part only).
 * Propagates the container geometry through the button hierarchy.
 */
static void SetButtonSize(button_info *ub, int w, int h)
{
	int i = 0;
	int dx;
	int dy;

	if (!ub || !(ub->flags.b_Container)) {
		return;
	}
	if (ub->c->num_rows == 0 || ub->c->num_columns == 0) {
		return;
	}
	if (ub->parent) {
		i = buttonNum(ub);
		ub->c->xpos = buttonXPos(ub, i);
		ub->c->ypos = buttonYPos(ub, i);
	}
	dx = buttonXPad(ub) + buttonFrame(ub);
	dy = buttonYPad(ub) + buttonFrame(ub);
	ub->c->xpos += dx;
	ub->c->ypos += dy;
	w -= 2 * dx;
	h -= 2 * dy;
	ub->c->width = w;
	ub->c->height = h;
	i = 0;
	while (i < ub->c->num_buttons) {
		if (ub->c->buttons[i] &&
		    ub->c->buttons[i]->flags.b_Container) {
			SetButtonSize(ub->c->buttons[i],
				buttonWidth(ub->c->buttons[i]),
				buttonHeight(ub->c->buttons[i]));
		}
		i++;
	}
}

static void print_container(container_info *c, int depth)
{
	int i;

	if (c == NULL) {
		return;
	}
	printf("%*scontainer %dx%d geometry=%d,%d %dx%d\n", depth * 2,
		"", c->num_columns, c->num_rows, c->xpos, c->ypos,
		c->width, c->height);
	for (i = 0; i < c->num_buttons; i++) {
		button_info *b = c->buttons[i];
		int x;
		int y;
		int w;
		int h;

		if (b == NULL) {
			continue;
		}
		x = c->num_columns > 0 ?
			c->xpos + c->width * b->BPosX / c->num_columns :
			c->xpos;
		w = c->num_columns > 0 ?
			c->width * (b->BPosX + (int)b->BWidth) /
			c->num_columns - c->width * b->BPosX /
			c->num_columns : c->width;
		y = c->num_rows > 0 ?
			c->ypos + c->height * b->BPosY / c->num_rows :
			c->ypos;
		h = c->num_rows > 0 ?
			c->height * (b->BPosY + (int)b->BHeight) /
			c->num_rows - c->height * b->BPosY /
			c->num_rows : c->height;
		printf("%*s%s id=%s geom=%d,%d %dx%d colorset=%d%s%s%s%s "
			"icon=%s\n", depth * 2 + 2, "",
			b->title != NULL && *b->title ? b->title :
			"(untitled)",
			b->id != NULL ? b->id : "-", x, y, w, h,
			b->flags.b_Colorset ? b->colorset : -1,
			b->flags.b_Container ? " container" : "",
			b->flags.b_Icon ? " icon" : "",
			b->flags.b_Action ? " action" : "",
			b->flags.b_Swallow ? " swallow" : "",
			b->icon_file != NULL ? b->icon_file : "-");
		if (b->flags.b_Container && b->c != NULL) {
			print_container(b->c, depth + 1);
		}
	}
}

static button_info *fb_parse_internal(const char *const *lines, int nlines,
	int screen_w, int screen_h)
{
	char **copy;
	int i;

	copy = calloc((size_t)(nlines > 0 ? nlines : 1), sizeof(char *));
	for (i = 0; i < nlines; i++) {
		copy[i] = strdup(lines[i]);
	}
	MyName = strdup("FrontPanel");
	imagePath = strdup("vendor/nscde/data/icons:/usr/share/icons");
	Dpy = (Display *)1;
	Root = 1;
	screen = 0;
	dpw = screen_w;
	dph = screen_h;
	Width = screen_w;
	Height = screen_h;
	AllocColorset(256);
	UberButton = calloc(1, sizeof(button_info));
	UberButton->BWidth = 1;
	UberButton->BHeight = 1;
	MakeContainer(UberButton);
	UberButton->title = MyName;
	UberButton->swallow = 1;
	fb_set_config_lines(copy, nlines);
	ParseConfiguration(UberButton);
	ShuffleButtons(UberButton);
	NumberButtons(UberButton);
	{
		int maxx = 0;
		int maxy = 0;

		RecursiveLoadData(UberButton, &maxx, &maxy);
	}
	SetButtonSize(UberButton, UberButton->c->num_columns,
		UberButton->c->num_rows);
	{
		/* Swallow buttons keep b_Hangon set until the swallowed
		 * window appears (which needs X11). Without Xwayland the
		 * window never comes, and draw.c would paint the pressed
		 * Pixmap colorset, which has no background colour. Drop
		 * the flag so the button Colorset is used instead. */
		button_info *ub = UberButton;
		button_info *b = NULL;
		int button = -1;

		while (NextButton(&ub, &b, &button, 1)) {
			b->flags.b_Hangon = 0;
		}
	}
	return UberButton;
}

static int count_live_children(container_info *c)
{
	int i;
	int n = 0;

	for (i = 0; i < c->num_buttons; i++) {
		if (c->buttons[i] != NULL) {
			n++;
		}
	}
	return n;
}

static struct fb_node *build_children(container_info *c, int *out_count)
{
	struct fb_node *nodes;
	int i;
	int idx = 0;

	*out_count = 0;
	if (c == NULL || c->num_buttons <= 0) {
		return NULL;
	}
	*out_count = count_live_children(c);
	if (*out_count == 0) {
		return NULL;
	}
	nodes = calloc((size_t)*out_count, sizeof(struct fb_node));
	for (i = 0; i < c->num_buttons; i++) {
		button_info *b = c->buttons[i];
		struct fb_node *n;

		if (b == NULL) {
			continue;
		}
		n = &nodes[idx++];
		int x;
		int y;
		int w;
		int h;

		if (b == NULL) {
			continue;
		}
		x = c->num_columns > 0 ?
			c->xpos + c->width * b->BPosX / c->num_columns :
			c->xpos;
		w = c->num_columns > 0 ?
			c->width * (b->BPosX + (int)b->BWidth) /
			c->num_columns - c->width * b->BPosX /
			c->num_columns : c->width;
		y = c->num_rows > 0 ?
			c->ypos + c->height * b->BPosY / c->num_rows :
			c->ypos;
		h = c->num_rows > 0 ?
			c->height * (b->BPosY + (int)b->BHeight) /
			c->num_rows - c->height * b->BPosY /
			c->num_rows : c->height;
		n->x = x;
		n->y = y;
		n->w = w;
		n->h = h;
		n->colorset = b->flags.b_Colorset ? b->colorset : -1;
		n->frame = buttonFrameSigned(b);
		n->is_container = b->flags.b_Container;
		n->is_swallow = b->flags.b_Swallow != 0;
		if (b->id != NULL) {
			snprintf(n->id, sizeof(n->id), "%s", b->id);
		}
		if (b->icon_file != NULL) {
			snprintf(n->icon, sizeof(n->icon), "%s",
				b->icon_file);
		}
		if (b->c != NULL) {
			n->children = build_children(b->c, &n->nchildren);
		}
	}
	return nodes;
}

int fb_layout_build(const char *const *lines, int nlines, int screen_w,
	int screen_h, struct fb_node **out)
{
	button_info *ub;

	if (out == NULL) {
		return -1;
	}
	*out = NULL;
	ub = fb_parse_internal(lines, nlines, screen_w, screen_h);
	if (ub == NULL || ub->c == NULL) {
		return -1;
	}
	*out = calloc(1, sizeof(struct fb_node));
	(*out)->x = ub->c->xpos;
	(*out)->y = ub->c->ypos;
	(*out)->w = ub->c->width;
	(*out)->h = ub->c->height;
	(*out)->is_container = 1;
	snprintf((*out)->id, sizeof((*out)->id), "FrontPanel");
	(*out)->children = build_children(ub->c, &(*out)->nchildren);
	return 0;
}

void fb_set_colorset(int index, unsigned long fg, unsigned long bg,
	unsigned long hilite, unsigned long shadow)
{
	if (index < 0 || index >= 256) {
		return;
	}
	if (Colorset == NULL) {
		Colorset = calloc(256, sizeof(colorset_t));
		nColorsets = 256;
		if (Colorset == NULL) {
			return;
		}
	}
	Colorset[index].fg = fg;
	Colorset[index].bg = bg;
	Colorset[index].hilite = hilite;
	Colorset[index].shadow = shadow;
	Colorset[index].pixmap = None;
}

void fb_render(cairo_t *cr, int origin_x, int origin_y)
{
	button_info *b = NULL;
	int button = -1;
	int cset;

	if (cr == NULL || UberButton == NULL) {
		return;
	}
	fb_set_draw_target(cr, origin_x, origin_y);
	cset = UberButton->c->flags.b_Colorset ?
		UberButton->c->colorset : -1;
	if (cset >= 0 && Colorset != NULL) {
		cairo_set_source_rgb(cr,
			((Colorset[cset].bg >> 16) & 0xff) / 255.0,
			((Colorset[cset].bg >> 8) & 0xff) / 255.0,
			(Colorset[cset].bg & 0xff) / 255.0);
	} else {
		cairo_set_source_rgb(cr, 0x99 / 255.0, 0x99 / 255.0,
			0x99 / 255.0);
	}
	cairo_rectangle(cr, origin_x, origin_y, UberButton->c->width,
		UberButton->c->height);
	cairo_fill(cr);
	{
		button_info *ub = UberButton;

		while (NextButton(&ub, &b, &button, 1)) {
			RedrawButton(b, DRAW_ALL, NULL);
		}
	}
}

void fb_layout_free(struct fb_node *node)
{
	int i;

	if (node == NULL) {
		return;
	}
	for (i = 0; i < node->nchildren; i++) {
		fb_layout_free(&node->children[i]);
	}
	free(node->children);
	free(node);
}

int fb_layout_run(const char *const *lines, int nlines, int screen_w,
	int screen_h)
{
	button_info *ub = fb_parse_internal(lines, nlines, screen_w, screen_h);

	if (ub == NULL || ub->c == NULL) {
		return 1;
	}
	printf("root: %dx%d buttons, %ux%u units\n",
		ub->c->num_columns, ub->c->num_rows,
		ub->BWidth, ub->BHeight);
	print_container(ub->c, 0);
	return 0;
}
