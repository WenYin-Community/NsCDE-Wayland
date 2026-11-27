/*
 * Cairo backend for the vendored FvwmButtons drawing code.
 *
 * The original draw.c/icons.c render through Xlib (XFillRectangle,
 * XChangeGC, XSetClipRectangles, PGraphicsRenderPicture, Flocale fonts).
 * These shims redirect every primitive to a cairo context so the original
 * drawing logic (RelieveButton/RedrawButton/MakeButton/DrawTitle) runs
 * unchanged.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "config.h"

#include <cairo/cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <pango/pangocairo.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "libs/fvwmlib.h"
#include "libs/Flocale.h"
#include "libs/Picture.h"
#include "libs/PictureGraphics.h"
#include "libs/Colorset.h"
#include "FvwmButtons.h"

cairo_t *fb_cr;
int fb_ox;
int fb_oy;
static unsigned long fb_fg_normal = 0;
static unsigned long fb_fg_shadow = 0;
static int fb_clip_saved;

static unsigned long fb_gc_color(GC gc)
{
	return gc == ShadowGC ? fb_fg_shadow : fb_fg_normal;
}

void fb_set_draw_target(cairo_t *cr, int origin_x, int origin_y)
{
	fb_cr = cr;
	fb_ox = origin_x;
	fb_oy = origin_y;
	fb_clip_saved = 0;
}

static void fb_rgb(cairo_t *cr, unsigned long pixel)
{
	cairo_set_source_rgb(cr, ((pixel >> 16) & 0xff) / 255.0,
		((pixel >> 8) & 0xff) / 255.0, (pixel & 0xff) / 255.0);
}

/* --------------------------------------------------------------------- */
/* X11 drawing primitives                                                */
/* --------------------------------------------------------------------- */

int XChangeGC(Display *dpy, GC gc, unsigned long mask, XGCValues *values)
{
	(void)dpy;
	(void)gc;
	if ((mask & GCForeground) && values != NULL) {
		if (gc == ShadowGC) {
			fb_fg_shadow = values->foreground;
		} else {
			fb_fg_normal = values->foreground;
		}
	}
	return 0;
}

int XSetForeground(Display *dpy, GC gc, unsigned long pixel)
{
	(void)dpy;
	if (gc == ShadowGC) {
		fb_fg_shadow = pixel;
	} else {
		fb_fg_normal = pixel;
	}
	return 0;
}

int XFillRectangle(Display *dpy, Drawable win, GC gc, int x, int y,
	unsigned int w, unsigned int h)
{
	(void)dpy;
	(void)win;
	(void)gc;
	if (fb_cr == NULL) {
		return 0;
	}
	fb_rgb(fb_cr, fb_gc_color(gc));
	cairo_rectangle(fb_cr, x + fb_ox, y + fb_oy, w, h);
	cairo_fill(fb_cr);
	return 0;
}

int XDrawLine(Display *dpy, Drawable win, GC gc, int x1, int y1, int x2,
	int y2)
{
	(void)dpy;
	(void)win;
	(void)gc;
	if (fb_cr == NULL) {
		return 0;
	}
	fb_rgb(fb_cr, fb_gc_color(gc));
	cairo_set_line_width(fb_cr, 1);
	cairo_move_to(fb_cr, x1 + fb_ox + 0.5, y1 + fb_oy + 0.5);
	cairo_line_to(fb_cr, x2 + fb_ox + 0.5, y2 + fb_oy + 0.5);
	cairo_stroke(fb_cr);
	return 0;
}

int XSetClipRectangles(Display *dpy, GC gc, int clip_x_origin,
	int clip_y_origin, XRectangle *rectangles, int n, int ordering)
{
	(void)dpy;
	(void)gc;
	(void)ordering;
	if (fb_cr == NULL || rectangles == NULL || n <= 0) {
		return 0;
	}
	cairo_save(fb_cr);
	cairo_rectangle(fb_cr,
		rectangles[0].x + clip_x_origin + fb_ox,
		rectangles[0].y + clip_y_origin + fb_oy,
		rectangles[0].width, rectangles[0].height);
	cairo_clip(fb_cr);
	fb_clip_saved = 1;
	return 0;
}

int XSetClipMask(Display *dpy, GC gc, Pixmap mask)
{
	(void)dpy;
	(void)gc;
	if (mask == None && fb_clip_saved && fb_cr != NULL) {
		cairo_restore(fb_cr);
		fb_clip_saved = 0;
	}
	return 0;
}

int XClearArea(Display *dpy, Window win, int x, int y, unsigned int w,
	unsigned int h, Bool exposures)
{
	(void)dpy;
	(void)win;
	(void)x;
	(void)y;
	(void)w;
	(void)h;
	(void)exposures;
	return 0;
}

int XMoveWindow(Display *dpy, Window win, int x, int y)
{
	(void)dpy;
	(void)win;
	(void)x;
	(void)y;
	return 0;
}

int XMoveResizeWindow(Display *dpy, Window win, int x, int y,
	unsigned int w, unsigned int h)
{
	(void)dpy;
	(void)win;
	(void)x;
	(void)y;
	(void)w;
	(void)h;
	return 0;
}

int XSetWindowBorderWidth(Display *dpy, Window win, unsigned int width)
{
	(void)dpy;
	(void)win;
	(void)width;
	return 0;
}

Region XCreateRegion(void)
{
	return (Region)1;
}

int XDestroyRegion(Region region)
{
	(void)region;
	return 0;
}

int XUnionRectWithRegion(XRectangle *rect, Region src, Region dest)
{
	(void)rect;
	(void)src;
	(void)dest;
	return 0;
}

/* --------------------------------------------------------------------- */
/* Fvwm graphics helpers                                                  */
/* --------------------------------------------------------------------- */

void SetClippedRectangleBackground(Display *dpy, Window win, int x, int y,
	int w, int h, XRectangle *clip, colorset_t *cs, unsigned int depth,
	GC gc)
{
	(void)dpy;
	(void)win;
	(void)clip;
	(void)depth;
	(void)gc;
	if (fb_cr == NULL || cs == NULL) {
		return;
	}
	fb_rgb(fb_cr, cs->bg);
	cairo_rectangle(fb_cr, x + fb_ox, y + fb_oy, w, h);
	cairo_fill(fb_cr);
}

void PGraphicsRenderPicture(Display *dpy, Window win, FvwmPicture *pic,
	FvwmRenderAttributes *fra, Drawable d, GC gc, GC mono_gc,
	GC alpha_gc, int src_x, int src_y, int src_w, int src_h, int dest_x,
	int dest_y, int dest_w, int dest_h, int do_repeat)
{
	cairo_surface_t *surface;
	double sx;
	double sy;

	(void)dpy;
	(void)win;
	(void)fra;
	(void)d;
	(void)gc;
	(void)mono_gc;
	(void)alpha_gc;
	(void)do_repeat;
	if (fb_cr == NULL || pic == NULL || src_w <= 0 || src_h <= 0 ||
	    dest_w <= 0 || dest_h <= 0) {
		return;
	}
	surface = (cairo_surface_t *)(uintptr_t)pic->picture;
	if (surface == NULL) {
		return;
	}
	sx = (double)dest_w / src_w;
	sy = (double)dest_h / src_h;
	cairo_save(fb_cr);
	cairo_rectangle(fb_cr, dest_x + fb_ox, dest_y + fb_oy, dest_w,
		dest_h);
	cairo_clip(fb_cr);
	cairo_translate(fb_cr, dest_x + fb_ox, dest_y + fb_oy);
	cairo_scale(fb_cr, sx, sy);
	cairo_set_source_surface(fb_cr, surface, -src_x, -src_y);
	cairo_paint(fb_cr);
	cairo_restore(fb_cr);
}

/* --------------------------------------------------------------------- */
/* FvwmPicture loading (gdk-pixbuf -> cairo surface)                     */
/* --------------------------------------------------------------------- */

static cairo_surface_t *fb_pixbuf_surface(GdkPixbuf *pb)
{
	int w = gdk_pixbuf_get_width(pb);
	int h = gdk_pixbuf_get_height(pb);
	int nch = gdk_pixbuf_get_n_channels(pb);
	int stride = gdk_pixbuf_get_rowstride(pb);
	const unsigned char *src = gdk_pixbuf_get_pixels(pb);
	cairo_surface_t *surface;
	unsigned char *dst;
	int dst_stride;
	int x;
	int y;

	surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	dst = cairo_image_surface_get_data(surface);
	dst_stride = cairo_image_surface_get_stride(surface);
	for (y = 0; y < h; y++) {
		for (x = 0; x < w; x++) {
			const unsigned char *sp = src + y * stride + x * nch;
			unsigned char r = sp[0];
			unsigned char g = nch >= 3 ? sp[1] : sp[0];
			unsigned char b = nch >= 3 ? sp[2] : sp[0];
			unsigned char a = nch == 4 ? sp[3] : 255;
			unsigned int v = ((unsigned int)a << 24) |
				((unsigned int)(r * a / 255) << 16) |
				((unsigned int)(g * a / 255) << 8) |
				(unsigned int)(b * a / 255);

			*(unsigned int *)(dst + y * dst_stride + x * 4) = v;
		}
	}
	cairo_surface_mark_dirty(surface);
	return surface;
}

static char *fb_find_picture(const char *path, const char *name, char *out,
	size_t outsz)
{
	const char *p = path;

	if (name == NULL || *name == '\0') {
		return NULL;
	}
	if (name[0] == '/') {
		snprintf(out, outsz, "%s", name);
		return out;
	}
	while (p != NULL && *p != '\0') {
		const char *end = strchr(p, ':');
		size_t len = end != NULL ? (size_t)(end - p) : strlen(p);

		if (len > 0 && len + strlen(name) + 2 < outsz) {
			snprintf(out, outsz, "%.*s/%s", (int)len, p, name);
			if (access(out, R_OK) == 0) {
				return out;
			}
		}
		if (end == NULL) {
			break;
		}
		p = end + 1;
	}
	return NULL;
}

FvwmPicture *PCacheFvwmPicture(Display *dpy, Window win, char *ImagePath,
	const char *pictureName, FvwmPictureAttributes fpa)
{
	char path[4096];
	char full[4096];
	GdkPixbuf *pb;
	FvwmPicture *pic;

	(void)dpy;
	(void)win;
	(void)fpa;
	if (fb_find_picture(ImagePath != NULL ? ImagePath : imagePath,
	    pictureName, full, sizeof(full)) == NULL) {
		return NULL;
	}
	snprintf(path, sizeof(path), "%s", full);
	pb = gdk_pixbuf_new_from_file(path, NULL);
	if (pb == NULL) {
		return NULL;
	}
	pic = calloc(1, sizeof(*pic));
	if (pic == NULL) {
		g_object_unref(pb);
		return NULL;
	}
	pic->name = strdup(pictureName);
	pic->picture = (Pixmap)(uintptr_t)fb_pixbuf_surface(pb);
	pic->width = (unsigned int)gdk_pixbuf_get_width(pb);
	pic->height = (unsigned int)gdk_pixbuf_get_height(pb);
	pic->depth = 32;
	pic->count = 1;
	g_object_unref(pb);
	return pic;
}

void PDestroyFvwmPicture(Display *dpy, FvwmPicture *pic)
{
	(void)dpy;
	if (pic == NULL) {
		return;
	}
	if (pic->picture != None) {
		cairo_surface_destroy((cairo_surface_t *)(uintptr_t)
			pic->picture);
	}
	free(pic->name);
	free(pic);
}

/* --------------------------------------------------------------------- */
/* Standalone image helpers (pclock dial and friends)                    */
/* --------------------------------------------------------------------- */

cairo_surface_t *fb_load_picture(const char *path, int w, int h)
{
	GdkPixbuf *pb;
	cairo_surface_t *surface;

	if (path == NULL || path[0] == '\0' || w <= 0 || h <= 0) {
		return NULL;
	}
	pb = gdk_pixbuf_new_from_file_at_scale(path, w, h, TRUE, NULL);
	if (pb == NULL) {
		return NULL;
	}
	surface = fb_pixbuf_surface(pb);
	g_object_unref(pb);
	if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surface);
		return NULL;
	}
	return surface;
}

int fb_draw_picture(cairo_t *cr, const char *path, int x, int y, int w,
	int h)
{
	cairo_surface_t *surface = fb_load_picture(path, w, h);

	if (cr == NULL || surface == NULL) {
		return -1;
	}
	cairo_save(cr);
	cairo_set_source_surface(cr, surface, x, y);
	cairo_rectangle(cr, x, y, w, h);
	cairo_fill(cr);
	cairo_restore(cr);
	cairo_surface_destroy(surface);
	return 0;
}

/* --------------------------------------------------------------------- */
/* Flocale fonts (Pango)                                                  */
/* --------------------------------------------------------------------- */

static PangoFontDescription *fb_font_desc(FlocaleFont *ff)
{
	const char *name = ff->name != NULL ? ff->name : "";
	char *colon;
	char buf[256];

	snprintf(buf, sizeof(buf), "%s", name);
	colon = strrchr(buf, ':');
	if (colon != NULL) {
		*colon = '\0';
	}
	{
		char *p = buf;

		while (*p != '\0' && *p != ' ') {
			p++;
		}
	}
	return pango_font_description_from_string(
		buf[0] != '\0' ? buf : "Sans 10");
}

FlocaleFont *FlocaleLoadFont(Display *dpy, char *fontname, char *module)
{
	FlocaleFont *ff;
	cairo_surface_t *surface;
	cairo_t *cr;
	PangoLayout *layout;
	PangoFontDescription *desc;
	int width = 0;
	int height = 0;

	(void)dpy;
	(void)module;
	ff = calloc(1, sizeof(*ff));
	if (ff == NULL) {
		return NULL;
	}
	ff->name = strdup(fontname != NULL ? fontname : "Sans 10");
	ff->count = 1;
	surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
	cr = cairo_create(surface);
	layout = pango_cairo_create_layout(cr);
	desc = fb_font_desc(ff);
	pango_layout_set_font_description(layout, desc);
	pango_layout_set_text(layout, "Mg", -1);
	pango_layout_get_pixel_size(layout, &width, &height);
	ff->height = height > 0 ? height : 12;
	ff->ascent = ff->height * 3 / 4;
	ff->descent = ff->height - ff->ascent;
	pango_font_description_free(desc);
	g_object_unref(layout);
	cairo_destroy(cr);
	cairo_surface_destroy(surface);
	return ff;
}

int FlocaleTextWidth(FlocaleFont *ff, char *str, int sl)
{
	cairo_surface_t *surface;
	cairo_t *cr;
	PangoLayout *layout;
	PangoFontDescription *desc;
	int width = 0;

	if (ff == NULL || str == NULL) {
		return 0;
	}
	surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
	cr = cairo_create(surface);
	layout = pango_cairo_create_layout(cr);
	desc = fb_font_desc(ff);
	pango_layout_set_font_description(layout, desc);
	pango_layout_set_text(layout, str, sl);
	pango_layout_get_pixel_size(layout, &width, NULL);
	pango_font_description_free(desc);
	g_object_unref(layout);
	cairo_destroy(cr);
	cairo_surface_destroy(surface);
	return width;
}

void FlocaleDrawString(Display *dpy, FlocaleFont *ff,
	FlocaleWinString *fstring, unsigned long flags)
{
	PangoLayout *layout;
	PangoFontDescription *desc;
	unsigned long color = 0x000000;
	int ascent;

	(void)dpy;
	(void)flags;
	if (fb_cr == NULL || ff == NULL || fstring == NULL ||
	    fstring->str == NULL) {
		return;
	}
	if (fstring->colorset != NULL) {
		color = fstring->colorset->fg;
	}
	layout = pango_cairo_create_layout(fb_cr);
	desc = fb_font_desc(ff);
	pango_layout_set_font_description(layout, desc);
	pango_layout_set_text(layout, fstring->str, -1);
	ascent = ff->ascent > 0 ? ff->ascent : 9;
	fb_rgb(fb_cr, color);
	cairo_move_to(fb_cr, fstring->x + fb_ox,
		fstring->y + fb_oy - ascent);
	pango_cairo_show_layout(fb_cr, layout);
	pango_font_description_free(desc);
	g_object_unref(layout);
}

/* --------------------------------------------------------------------- */
/* Additional fvwm graphics symbols used by draw.c/icons.c               */
/* --------------------------------------------------------------------- */

unsigned int Pdepth = 24;

Status FGetWMNormalHints(Display *display, Window w,
	XSizeHints *hints_return, long *supplied_return)
{
	(void)display;
	(void)w;
	(void)hints_return;
	(void)supplied_return;
	return 0;
}

Bool frect_get_intersection(int x1, int y1, int w1, int h1, int x2, int y2,
	int w2, int h2, XRectangle *r)
{
	int left = x1 > x2 ? x1 : x2;
	int top = y1 > y2 ? y1 : y2;
	int right = (x1 + w1) < (x2 + w2) ? (x1 + w1) : (x2 + w2);
	int bottom = (y1 + h1) < (y2 + h2) ? (y1 + h1) : (y2 + h2);

	if (left >= right || top >= bottom) {
		return False;
	}
	if (r != NULL) {
		r->x = (short)left;
		r->y = (short)top;
		r->width = (unsigned short)(right - left);
		r->height = (unsigned short)(bottom - top);
	}
	return True;
}

void do_relieve_rectangle(Display *dpy, Drawable d, int x, int y, int w,
	int h, GC ReliefGC, GC ShadowGC, int line_width,
	Bool use_alternate_shading)
{
	int lw = line_width > 0 ? line_width : 1;

	(void)dpy;
	(void)d;
	(void)use_alternate_shading;
	if (w <= 0 || h <= 0) {
		return;
	}
	/* top/left in relief, bottom/right in shadow (CDE bevel) */
	XFillRectangle(dpy, d, ReliefGC, x, y, w, lw);
	XFillRectangle(dpy, d, ReliefGC, x, y, lw, h);
	XFillRectangle(dpy, d, ShadowGC, x, y + h - lw, w, lw);
	XFillRectangle(dpy, d, ShadowGC, x + w - lw, y, lw, h);
}

void DrawTrianglePattern(Display *dpy, Drawable d, GC ReliefGC, GC ShadowGC,
	GC FillGC, int x, int y, int width, int height, int bw,
	char orientation, Bool draw_relief, Bool do_fill, Bool is_pressed)
{
	(void)dpy;
	(void)d;
	(void)ReliefGC;
	(void)ShadowGC;
	(void)FillGC;
	(void)x;
	(void)y;
	(void)width;
	(void)height;
	(void)bw;
	(void)orientation;
	(void)draw_relief;
	(void)do_fill;
	(void)is_pressed;
}
