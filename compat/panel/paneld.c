/*
 * nscde-paneld — FrontPanel host (Phase 3, C1 embedding).
 *
 * Creates a wlr-layer-shell bottom panel (79 px exclusive zone) and
 * embeds one or more FvwmScript applets **in the same Wayland client**
 * as wl_subsurfaces. Cross-client window embedding does not exist in
 * the Wayland protocol; in-process subsurfaces are the C1 architecture
 * from docs/fvwmscript-compat-evaluation.md.
 *
 * Applets use the shared libfvwmscript-core runtime: the vendored fvwm3
 * grammar, Init execution, PeriodicTasks (once per second, fvwm3
 * semantics) and cairo/Pango widget rendering. Theme colors come from
 * vendor/nscde/data/fvwm/Colorset.fvwmconf.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _GNU_SOURCE

#include <cairo/cairo.h>
#include <ctype.h>
#include <errno.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <pango/pangocairo.h>
#include <fcntl.h>
#include <linux/memfd.h>
#include <math.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "actions.h"
#include "fvwmscript-core.h"
#include "sni.h"
#include "../fvwmbuttons/layout.h"
#include "../compatd/config.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define PANEL_HEIGHT 79
#define MAX_APPLETS 4
#define BUTTON_STEP 48
#define BUTTON_ICON 32
#define SUB_ROW 24
#define SUB_TITLE 24
#define MAX_THEME_COLORSETS 256

struct theme_colorset {
	int defined;
	unsigned long fg;
	unsigned long bg;
	unsigned long hilite;
	unsigned long shadow;
};

struct applet_slot {
	struct fvwm_applet *core;
	struct wl_surface *surface;
	struct wl_subsurface *subsurface;
	struct wl_buffer *buffer;
	void *pixels;
	size_t size;
	char path[4096];
	char name[256];
	char args[512];
	int x;
	int y;
	int w;
	int h;
	int explicit_x;
	int explicit_y;
	int explicit_w;
	int explicit_h;
	int init_rc;
};

struct panel {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_subcompositor *subcompositor;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;

	struct wl_surface *panel_surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	int width;
	int height;
	int configured;

	struct wl_buffer *panel_buffer;
	void *panel_pixels;
	size_t panel_size;

	struct applet_slot applets[MAX_APPLETS];
	int napplets;
	int next_applet_x;

	struct theme_colorset colorsets[MAX_THEME_COLORSETS];
	int ncolorsets;
	int default_colorset;
	char image_path[4096];
	char default_font[256];

	/* FrontPanel.actions / Subpanels.actions */
	struct fp_config fp;
	int fp_loaded;
	struct compat_config cfg;
	int cfg_loaded;
	struct fb_node *fb_root;
	int fb_loaded;
	int fb_x0;
	int btn1_taken;
	int clock_enabled;
	int clock_x, clock_y, clock_w, clock_h;
	long clock_last;
	cairo_surface_t *clock_dial;
	cairo_surface_t *button_icons[FP_MAX_BUTTONS];
	int button_x[FP_MAX_BUTTONS];
	int button_origin_x;
	int nbutton_icons;

	/* input */
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_surface *pointer_surface;
	double pointer_x;
	double pointer_y;

	/* subpanel overlay */
	struct wl_surface *sub_surface;
	struct wl_subsurface *sub_subsurface;
	struct wl_buffer *sub_buffer;
	void *sub_pixels;
	size_t sub_size;
	int sub_open;
	int sub_index;
	int sub_w;
	int sub_h;
	const struct fp_subpanel *sub_panel;
	struct {
		int x;
		int y;
		int w;
		int h;
		int entry;
	} sub_rects[FP_MAX_ENTRIES];
	int nsub_rects;
	cairo_surface_t *sub_icons[FP_MAX_ENTRIES];

	/* StatusNotifierItem tray */
	struct sni_host *sni;
	int sni_enabled;
	int autoclick_tray;
	long tray_item_seen;

	/* headless interaction hook */
	int autoclick_ms;
	int autoclick_applet;
	int autoclick_applet_done;
	int autoclick_btn;
	int autoclick_entry;
	int autoclick_done;
	long autoclick_entry_at;

	int running;
	int autoexit_ms;
	long started_ms;
};

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void log_msg(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "nscde-paneld: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

/* --- shm buffers ------------------------------------------------------ */

static int create_shm_file(size_t size)
{
	int fd = memfd_create("nscde-paneld", MFD_CLOEXEC);

	if (fd < 0) {
		fd = shm_open("/nscde-paneld", O_CREAT | O_RDWR | O_EXCL, 0600);
		if (fd >= 0) {
			shm_unlink("/nscde-paneld");
		}
	}
	if (fd < 0) {
		return -1;
	}
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static struct wl_buffer *make_buffer(struct panel *p, int width, int height,
	void **pixels, size_t *pixels_size)
{
	int stride = width * 4;
	size_t size = (size_t)stride * height;
	int fd = create_shm_file(size);
	struct wl_shm_pool *pool;
	struct wl_buffer *buffer;

	if (fd < 0) {
		return NULL;
	}
	*pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (*pixels == MAP_FAILED) {
		close(fd);
		*pixels = NULL;
		return NULL;
	}
	*pixels_size = size;
	pool = wl_shm_create_pool(p->shm, fd, (int32_t)size);
	buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride,
		WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return buffer;
}

/* --- theme (vendor data) ---------------------------------------------- */

static unsigned long parse_hex_color(const char *value)
{
	unsigned int r = 0;
	unsigned int g = 0;
	unsigned int b = 0;

	if (value == NULL || *value != '#') {
		return 0;
	}
	if (strlen(value) >= 13) {
		/* #rrrrggggbbbb (16 bit per channel) */
		if (sscanf(value + 1, "%4x%4x%4x", &r, &g, &b) != 3) {
			return 0;
		}
		return ((unsigned long)(r >> 8) << 16) |
			((unsigned long)(g >> 8) << 8) | (b >> 8);
	}
	if (sscanf(value + 1, "%2x%2x%2x", &r, &g, &b) != 3) {
		return 0;
	}
	return ((unsigned long)r << 16) | ((unsigned long)g << 8) | b;
}

static void load_theme(struct panel *p, const char *vendor)
{
	char path[4096];
	char line[2048];
	FILE *fp;

	p->default_colorset = 22;
	snprintf(p->image_path, sizeof(p->image_path),
		"%s/nscde/data/icons:/usr/local/share/icons:/usr/share/icons",
		vendor);
	snprintf(path, sizeof(path), "%s/nscde/data/fvwm/Colorset.fvwmconf",
		vendor);
	fp = fopen(path, "r");
	if (fp == NULL) {
		log_msg("theme: cannot read %s", path);
		return;
	}
	while (fgets(line, sizeof(line), fp) != NULL) {
		char *scan = line;
		char *fg;
		char *bg;
		char *hi;
		char *sh;
		int index;

		while (*scan == ' ' || *scan == '\t') {
			scan++;
		}
		if (strncasecmp(scan, "Colorset", 8) != 0) {
			continue;
		}
		scan += 8;
		index = (int)strtol(scan, &scan, 0);
		if (index < 0 || index >= MAX_THEME_COLORSETS) {
			continue;
		}
		fg = strstr(line, "fg #");
		bg = strstr(line, "bg #");
		hi = strstr(line, "hi #");
		sh = strstr(line, ", sh #");
		if (sh == NULL) {
			sh = strstr(line, " sh #");
		}
		if (fg == NULL || bg == NULL || hi == NULL || sh == NULL) {
			continue;
		}
		p->colorsets[index].defined = 1;
		p->colorsets[index].fg = parse_hex_color(fg + 3);
		p->colorsets[index].bg = parse_hex_color(bg + 3);
		p->colorsets[index].hilite = parse_hex_color(hi + 3);
		p->colorsets[index].shadow = parse_hex_color(sh + 5);
		p->ncolorsets++;
	}
	fclose(fp);
	log_msg("theme: %d colorset(s), image path %s", p->ncolorsets,
		p->image_path);
}

static void apply_theme(struct panel *p, struct applet_slot *slot)
{
	int i;

	for (i = 0; i < MAX_THEME_COLORSETS; i++) {
		if (!p->colorsets[i].defined) {
			continue;
		}
		fvwm_applet_set_colorset(slot->core, i,
			p->colorsets[i].fg, p->colorsets[i].bg,
			p->colorsets[i].hilite, p->colorsets[i].shadow);
	}
	fvwm_applet_set_default_colorset(slot->core, p->default_colorset);
	fvwm_applet_set_image_path(slot->core, p->image_path);
	if (p->default_font[0] != '\0') {
		fvwm_applet_set_default_font(slot->core, p->default_font);
	}
}

static void set_nscde_environment(const char *vendor)
{
	char path[4096];

	setenv("FVWM_IS_FVWM3", "1", 1);
	setenv("NSCDE_ROOT", vendor, 1);
	snprintf(path, sizeof(path), "%s/nscde/lib", vendor);
	setenv("NSCDE_LIBDIR", path, 1);
	snprintf(path, sizeof(path), "%s/nscde/nscde_tools", vendor);
	setenv("NSCDE_TOOLSDIR", path, 1);
	snprintf(path, sizeof(path), "%s/nscde/data", vendor);
	setenv("NSCDE_DATADIR", path, 1);
	snprintf(path, sizeof(path), "%s/nscde/lib/scripts", vendor);
	setenv("FVWM_SCRIPTDIR", path, 1);
	{
		const char *home = getenv("HOME");

		if (home != NULL) {
			snprintf(path, sizeof(path), "%s/.NsCDE", home);
			setenv("FVWM_USERDIR", path, 1);
			mkdir(path, 0755);
		}
	}
	if (getenv("NSCDE_FONT_DPI") == NULL) {
		setenv("NSCDE_FONT_DPI", "96", 1);
	}
}

/* --- drawing ---------------------------------------------------------- */

static void panel_text(cairo_t *cr, int x, int y, int w, int h,
	const char *text, unsigned long color, double size)
{
	PangoLayout *layout;
	PangoFontDescription *font;
	int th;

	if (text == NULL || *text == '\0') {
		return;
	}
	layout = pango_cairo_create_layout(cr);
	font = pango_font_description_from_string("sans");
	pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
	pango_layout_set_font_description(layout, font);
	pango_layout_set_text(layout, text, -1);
	pango_layout_set_width(layout, w * PANGO_SCALE);
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	pango_layout_get_pixel_size(layout, NULL, &th);
	cairo_set_source_rgb(cr, ((color >> 16) & 0xff) / 255.0,
		((color >> 8) & 0xff) / 255.0, (color & 0xff) / 255.0);
	cairo_move_to(cr, x, y + (h - th) / 2.0);
	pango_cairo_show_layout(cr, layout);
	pango_font_description_free(font);
	g_object_unref(layout);
}

static cairo_surface_t *pixbuf_to_surface(GdkPixbuf *pb, int size)
{
	GdkPixbuf *scaled;
	cairo_surface_t *surface;
	unsigned char *dst;
	int dst_stride;
	int w;
	int h;
	int nch;
	int stride;
	int x;
	int y;

	if (pb == NULL) {
		return NULL;
	}
	scaled = gdk_pixbuf_scale_simple(pb, size, size,
		GDK_INTERP_BILINEAR);
	if (scaled == NULL) {
		return NULL;
	}
	w = gdk_pixbuf_get_width(scaled);
	h = gdk_pixbuf_get_height(scaled);
	nch = gdk_pixbuf_get_n_channels(scaled);
	stride = gdk_pixbuf_get_rowstride(scaled);
	surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	dst = cairo_image_surface_get_data(surface);
	dst_stride = cairo_image_surface_get_stride(surface);
	{
		const unsigned char *src = gdk_pixbuf_get_pixels(scaled);

		for (y = 0; y < h; y++) {
			for (x = 0; x < w; x++) {
				const unsigned char *sp = src + y * stride +
					x * nch;
				unsigned char r = sp[0];
				unsigned char g = nch >= 3 ? sp[1] : sp[0];
				unsigned char b = nch >= 3 ? sp[2] : sp[0];
				unsigned char a = nch == 4 ? sp[3] : 255;
				unsigned int v = ((unsigned int)a << 24) |
					((unsigned int)(r * a / 255) << 16) |
					((unsigned int)(g * a / 255) << 8) |
					(unsigned int)(b * a / 255);

				*(unsigned int *)(dst + y * dst_stride +
					x * 4) = v;
			}
		}
	}
	cairo_surface_mark_dirty(surface);
	g_object_unref(scaled);
	return surface;
}

static int resolve_icon_path(struct panel *p, const char *icon, char *out,
	size_t outsz)
{
	const char *pth = p->image_path;

	if (icon == NULL || *icon == '\0') {
		return -1;
	}
	if (icon[0] == '/') {
		snprintf(out, outsz, "%s", icon);
		return access(out, R_OK) == 0 ? 0 : -1;
	}
	while (pth != NULL && *pth != '\0') {
		const char *end = strchr(pth, ':');
		size_t len = end != NULL ? (size_t)(end - pth) : strlen(pth);
		char candidate[4096];

		if (len > 0 && len + strlen(icon) + 2 < sizeof(candidate)) {
			snprintf(candidate, sizeof(candidate), "%.*s/%s",
				(int)len, pth, icon);
			if (access(candidate, R_OK) == 0) {
				snprintf(out, outsz, "%s", candidate);
				return 0;
			}
		}
		if (end == NULL) {
			break;
		}
		pth = end + 1;
	}
	return -1;
}

static int fp_button_visible(const struct fp_button *b)
{
	if (b->is_applet) {
		return 0; /* represented by an embedded applet */
	}
	if (strstr(b->command, "f_EmptyFrontPanelLauncher") != NULL) {
		return 0;
	}
	return 1;
}

static void preload_button_icons(struct panel *p)
{
	int i;
	int slot = 0;

	for (i = 0; i < p->fp.nbuttons; i++) {
		struct fp_button *b = &p->fp.buttons[i];
		cairo_surface_t *surface = NULL;
		GdkPixbuf *pb;
		char path[4096];

		if (!fp_button_visible(b)) {
			p->button_x[i] = -1;
			continue;
		}
		p->button_x[i] = p->button_origin_x + slot * BUTTON_STEP;
		slot++;
		if (b->icon[0] == '\0' || b->is_applet ||
		    strcmp(b->icon, "__ICON8__") == 0 ||
		    strcmp(b->icon, "__SPECIAL8__") == 0) {
			continue;
		}
		if (resolve_icon_path(p, b->icon, path, sizeof(path)) != 0) {
			log_msg("frontpanel: icon missing %s", b->icon);
			continue;
		}
		pb = gdk_pixbuf_new_from_file(path, NULL);
		if (pb == NULL) {
			log_msg("frontpanel: icon missing %s", path);
			continue;
		}
		surface = pixbuf_to_surface(pb, BUTTON_ICON);
		g_object_unref(pb);
		if (surface != NULL) {
			p->button_icons[i] = surface;
			p->nbutton_icons++;
		}
	}
	log_msg("frontpanel: %d icon(s) loaded of %d button(s)",
		p->nbutton_icons, p->fp.nbuttons);
}

static void draw_buttons(struct panel *p, cairo_t *cr)
{
	int i;

	for (i = 0; i < p->fp.nbuttons; i++) {
		struct fp_button *b = &p->fp.buttons[i];
		int x = p->button_x[i];
		int y = (PANEL_HEIGHT - BUTTON_ICON) / 2;

		if (x < 0 || x + BUTTON_ICON > p->width) {
			continue;
		}
		if (p->button_icons[i] != NULL) {
			cairo_set_source_surface(cr, p->button_icons[i], x,
				y);
			cairo_paint(cr);
			continue;
		}
		/* Placeholder: applet/user slots and missing icons. */
		cairo_set_source_rgb(cr, 0x66 / 255.0, 0x66 / 255.0,
			0x66 / 255.0);
		cairo_rectangle(cr, x + 2, y + 2, BUTTON_ICON - 4,
			BUTTON_ICON - 4);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, 0xd2 / 255.0, 0xd2 / 255.0,
			0xd3 / 255.0);
		cairo_rectangle(cr, x + 2, y + 2, BUTTON_ICON - 4, 1);
		cairo_fill(cr);
		panel_text(cr, x + 4, y + 2, BUTTON_ICON - 8,
			BUTTON_ICON - 4, b->name, 0xffffff, 7.0);
	}
}

static void draw_tray(struct panel *p, cairo_t *cr)
{
	int n = sni_host_count(p->sni);
	int i;

	for (i = 0; i < n; i++) {
		cairo_surface_t *icon = sni_host_icon(p->sni, i);
		int box = 24;
		int x = p->width - 8 - (i + 1) * 28;
		int y = (PANEL_HEIGHT - box) / 2;
		int iw = 0;
		int ih = 0;

		if (icon != NULL) {
			sni_host_icon_size(p->sni, i, &iw, &ih);
			if (iw <= 0 || ih <= 0) {
				iw = box;
				ih = box;
			}
			cairo_save(cr);
			cairo_rectangle(cr, x, y, box, box);
			cairo_clip(cr);
			cairo_set_source_surface(cr, icon, x + (box - iw) / 2,
				y + (box - ih) / 2);
			cairo_paint(cr);
			cairo_restore(cr);
		} else {
			cairo_set_source_rgb(cr, 0x66 / 255.0, 0x66 / 255.0,
				0x66 / 255.0);
			cairo_rectangle(cr, x + 2, y + 2, box - 4, box - 4);
			cairo_fill(cr);
			panel_text(cr, x + 2, y + 2, box - 4, box - 4,
				"SNI", 0xffffff, 6.0);
		}
	}
}

static void draw_fb_node(struct panel *p, cairo_t *cr, struct fb_node *n)
{
	int i;

	if (n == NULL) {
		return;
	}
	if (n->is_container) {
		for (i = 0; i < n->nchildren; i++) {
			draw_fb_node(p, cr, &n->children[i]);
		}
		return;
	}
	{
		int x = p->fb_x0 + n->x;
		int y = n->y;
		struct theme_colorset *cs = (n->colorset >= 0 &&
			n->colorset < 256 && p->colorsets[n->colorset].defined) ?
			&p->colorsets[n->colorset] : NULL;

		if (cs != NULL) {
			cairo_set_source_rgb(cr,
				((cs->bg >> 16) & 0xff) / 255.0,
				((cs->bg >> 8) & 0xff) / 255.0,
				(cs->bg & 0xff) / 255.0);
			cairo_rectangle(cr, x, y, n->w, n->h);
			cairo_fill(cr);
			if (n->frame != 0) {
				cairo_set_source_rgb(cr,
					((cs->hilite >> 16) & 0xff) / 255.0,
					((cs->hilite >> 8) & 0xff) / 255.0,
					(cs->hilite & 0xff) / 255.0);
				cairo_rectangle(cr, x, y, n->w, 1);
				cairo_fill(cr);
				cairo_rectangle(cr, x, y, 1, n->h);
				cairo_fill(cr);
				cairo_set_source_rgb(cr,
					((cs->shadow >> 16) & 0xff) / 255.0,
					((cs->shadow >> 8) & 0xff) / 255.0,
					(cs->shadow & 0xff) / 255.0);
				cairo_rectangle(cr, x, y + n->h - 1, n->w, 1);
				cairo_fill(cr);
				cairo_rectangle(cr, x + n->w - 1, y, 1, n->h);
				cairo_fill(cr);
			}
		}
		if (n->icon[0] != '\0') {
			cairo_surface_t *icon;
			GdkPixbuf *pb;
			char path[4096];

			if (resolve_icon_path(p, n->icon, path,
			    sizeof(path)) == 0 &&
			    (pb = gdk_pixbuf_new_from_file(path, NULL)) != NULL) {
				int iw = gdk_pixbuf_get_width(pb);
				int ih = gdk_pixbuf_get_height(pb);
				int maxw = n->w - 4;
				int maxh = n->h - 4;

				if (iw > maxw || ih > maxh) {
					icon = NULL;
					g_object_unref(pb);
				} else {
					icon = pixbuf_to_surface(pb, iw);
					g_object_unref(pb);
				}
				if (icon != NULL) {
					cairo_set_source_surface(cr, icon,
						x + (n->w - iw) / 2,
						y + (n->h - ih) / 2);
					cairo_paint(cr);
					cairo_surface_destroy(icon);
				} else {
					/* scaled fallback */
					pb = gdk_pixbuf_new_from_file(path,
						NULL);
					if (pb != NULL) {
						int size = maxw < maxh ?
							maxw : maxh;

						icon = pixbuf_to_surface(
							pb, size);
						g_object_unref(pb);
						if (icon != NULL) {
							cairo_set_source_surface(
								cr, icon,
								x + (n->w - size) / 2,
								y + (n->h - size) / 2);
							cairo_paint(cr);
							cairo_surface_destroy(icon);
						}
					}
				}
			}
		}
	}
}

static void draw_fb_panel(struct panel *p, cairo_t *cr)
{
	int i;

	if (p->fb_root == NULL) {
		return;
	}
	for (i = 0; i < p->fb_root->nchildren; i++) {
		draw_fb_node(p, cr, &p->fb_root->children[i]);
	}
}

static void draw_clock(struct panel *p, cairo_t *cr);

static void draw_panel(struct panel *p)
{
	cairo_surface_t *image;
	cairo_t *cr;
	int stride = p->width * 4;

	image = cairo_image_surface_create_for_data(p->panel_pixels,
		CAIRO_FORMAT_ARGB32, p->width, p->height, stride);
	cr = cairo_create(image);
	if (p->fb_loaded && p->fb_root != NULL) {
		/* Original FvwmButtons drawing (draw.c) on a transparent
		 * layer; the panel content is a centered 1015x79 box. */
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		fb_render(cr, p->fb_x0, 0);
		draw_clock(p, cr);
	} else {
		/* CDE Face colour */
		cairo_set_source_rgb(cr, 0x99 / 255.0, 0x99 / 255.0,
			0x99 / 255.0);
		cairo_rectangle(cr, 0, 0, p->width, p->height);
		cairo_fill(cr);
		/* top highlight and bottom shadow */
		cairo_set_source_rgb(cr, 0xd2 / 255.0, 0xd2 / 255.0,
			0xd3 / 255.0);
		cairo_rectangle(cr, 0, 0, p->width, 2);
		cairo_fill(cr);
		cairo_set_source_rgb(cr, 0x4f / 255.0, 0x4f / 255.0,
			0x50 / 255.0);
		cairo_rectangle(cr, 0, p->height - 2, p->width, 2);
		cairo_fill(cr);
		if (p->fp_loaded) {
			draw_buttons(p, cr);
		}
	}
	if (p->sni != NULL) {
		draw_tray(p, cr);
	}
	cairo_destroy(cr);
	cairo_surface_flush(image);
	cairo_surface_destroy(image);
}

static void draw_applet(struct panel *p, struct applet_slot *slot)
{
	cairo_surface_t *image;
	cairo_t *cr;
	int stride = slot->w * 4;

	(void)p;
	image = cairo_image_surface_create_for_data(slot->pixels,
		CAIRO_FORMAT_ARGB32, slot->w, slot->h, stride);
	cr = cairo_create(image);
	fvwm_applet_draw(slot->core, cr, slot->w, slot->h);
	cairo_destroy(cr);
	cairo_surface_flush(image);
	cairo_surface_destroy(image);
}

static void commit_applet(struct applet_slot *slot)
{
	if (slot->surface == NULL || slot->buffer == NULL) {
		return;
	}
	wl_surface_attach(slot->surface, slot->buffer, 0, 0);
	wl_surface_damage_buffer(slot->surface, 0, 0, slot->w, slot->h);
	wl_surface_commit(slot->surface);
}

static void refresh_panel(struct panel *p)
{
	if (!p->configured || p->panel_buffer == NULL ||
	    p->panel_surface == NULL) {
		return;
	}
	draw_panel(p);
	wl_surface_attach(p->panel_surface, p->panel_buffer, 0, 0);
	wl_surface_damage_buffer(p->panel_surface, 0, 0, p->width,
		p->height);
	wl_surface_commit(p->panel_surface);
}

/* --- FvwmButtons tree helpers ----------------------------------------- */

static void open_subpanel(struct panel *p, int index);
static void exec_frontpanel_command(const char *command);

static struct fb_node *fb_find_id(struct fb_node *n, const char *id)
{
	int i;

	if (n == NULL || id == NULL) {
		return NULL;
	}
	if (strcmp(n->id, id) == 0) {
		return n;
	}
	for (i = 0; i < n->nchildren; i++) {
		struct fb_node *hit = fb_find_id(&n->children[i], id);

		if (hit != NULL) {
			return hit;
		}
	}
	return NULL;
}

static struct fb_node *fb_hit_node(struct fb_node *n, int x, int y)
{
	int i;

	if (n == NULL) {
		return NULL;
	}
	for (i = 0; i < n->nchildren; i++) {
		struct fb_node *child = &n->children[i];

		if (child->is_container) {
			struct fb_node *hit = fb_hit_node(child, x, y);

			if (hit != NULL) {
				return hit;
			}
			continue;
		}
		if (x >= child->x && x < child->x + child->w &&
		    y >= child->y && y < child->y + child->h) {
			return child;
		}
	}
	return NULL;
}

static void expand_cfg_text(struct panel *p, char *text, size_t size)
{
	char out[1024];

	if (!p->cfg_loaded || text == NULL || *text == '\0') {
		return;
	}
	config_expand(&p->cfg, text, out, sizeof(out));
	snprintf(text, size, "%s", out);
}

static void expand_fp_text(struct panel *p)
{
	int i;
	int j;

	for (i = 0; i < p->fp.nsubpanels; i++) {
		struct fp_subpanel *sp = &p->fp.subpanels[i];

		expand_cfg_text(p, sp->name, sizeof(sp->name));
		for (j = 0; j < sp->nentries; j++) {
			expand_cfg_text(p, sp->entries[j].title,
				sizeof(sp->entries[j].title));
		}
	}
}

static void place_applets_fb(struct panel *p)
{
	int i;

	for (i = 0; i < p->napplets; i++) {
		struct applet_slot *slot = &p->applets[i];
		const char *id = NULL;
		struct fb_node *node;

		if (strstr(slot->name, "MonthDay") != NULL) {
			id = "Btn2";
		} else if (strstr(slot->name, "CheckMail") != NULL) {
			id = "Btn5";
		} else if (strstr(slot->name, "pclock") != NULL) {
			id = "Btn1";
		} else if (strstr(slot->name, "FpLite") != NULL) {
			id = "FpLite";
		} else if (strstr(slot->name, "WSM") != NULL) {
			id = "FpWSM";
		}
		if (id == NULL) {
			continue;
		}
		if (strcmp(id, "Btn1") == 0) {
			p->btn1_taken = 1;
		}
		node = fb_find_id(p->fb_root, id);
		if (node == NULL) {
			continue;
		}
		slot->x = p->fb_x0 + node->x + (node->w - slot->w) / 2;
		slot->y = node->y + (node->h - slot->h) / 2;
		if (slot->x < 0) {
			slot->x = 0;
		}
		if (slot->y < 0) {
			slot->y = 0;
		}
		log_msg("fvwmbuttons: applet '%s' in %s at %d,%d",
			slot->name, id, slot->x, slot->y);
	}
}

/* --- pclock (Btn1) -----------------------------------------------------
 * Cairo port of NsCDE's X11 pclock: Fpclock.xpm dial with filled
 * triangle hands. Geometry follows pclock Graphics.c UpdateClock (the
 * same formula the retired GTK port used): hour pi/6*h + pi/360*m,
 * minute pi/30*m, second pi/30*s, hand width 4, lengths 16/22/22. */

static void clock_hand(cairo_t *cr, double cx, double cy, double scale,
	double angle, double len)
{
	double wsa = 4.0 * sin(angle);
	double wca = 4.0 * cos(angle);
	double tipx = cx + len * scale * sin(angle);
	double tipy = cy - len * scale * cos(angle);
	double b1x = cx + (-wsa + wca) * scale;
	double b1y = cy + (wca + wsa) * scale;
	double b2x = cx + (-wsa - wca) * scale;
	double b2y = cy + (wca - wsa) * scale;

	cairo_move_to(cr, tipx, tipy);
	cairo_line_to(cr, b1x, b1y);
	cairo_line_to(cr, b2x, b2y);
	cairo_close_path(cr);
	cairo_fill(cr);
}

static void draw_clock(struct panel *p, cairo_t *cr)
{
	double cx;
	double cy;
	double scale;
	double angle;
	time_t t;
	struct tm tm;
	int h;
	int m;
	int s;

	if (!p->clock_enabled) {
		return;
	}
	cx = p->clock_x + p->clock_w / 2.0;
	cy = p->clock_y + p->clock_h / 2.0;
	scale = (p->clock_w < p->clock_h ? p->clock_w : p->clock_h) / 64.0;
	cairo_save(cr);
	if (p->clock_dial != NULL) {
		cairo_set_source_surface(cr, p->clock_dial, p->clock_x,
			p->clock_y);
		cairo_paint(cr);
	} else {
		cairo_set_source_rgb(cr, 0x99 / 255.0, 0x99 / 255.0,
			0x99 / 255.0);
		cairo_rectangle(cr, p->clock_x, p->clock_y, p->clock_w,
			p->clock_h);
		cairo_fill(cr);
	}
	t = time(NULL);
	localtime_r(&t, &tm);
	h = tm.tm_hour % 12;
	m = tm.tm_min;
	s = tm.tm_sec;
	cairo_set_source_rgb(cr, 0, 0, 0);
	clock_hand(cr, cx, cy, scale, M_PI / 6.0 * h + M_PI / 360.0 * m,
		16.0);
	clock_hand(cr, cx, cy, scale, M_PI / 30.0 * m, 22.0);
	angle = M_PI / 30.0 * s;
	cairo_set_source_rgb(cr, 0xc0 / 255.0, 0, 0);
	cairo_set_line_width(cr, 1.0);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_move_to(cr, cx, cy);
	cairo_line_to(cr, cx + 22.0 * scale * sin(angle),
		cy - 22.0 * scale * cos(angle));
	cairo_stroke(cr);
	cairo_restore(cr);
}

static void setup_clock(struct panel *p)
{
	char path[4096];
	struct fb_node *node;
	int size;

	if (!p->fb_loaded || p->fb_root == NULL || p->btn1_taken) {
		return;
	}
	node = fb_find_id(p->fb_root, "Btn1");
	if (node == NULL) {
		return;
	}
	size = node->w < node->h ? node->w : node->h;
	if (size > 64) {
		size = 64;
	}
	size -= 2;
	if (size < 16) {
		return;
	}
	p->clock_x = p->fb_x0 + node->x + (node->w - size) / 2;
	p->clock_y = node->y + (node->h - size) / 2;
	p->clock_w = size;
	p->clock_h = size;
	snprintf(path, sizeof(path), "%s/icons/NsCDE/Fpclock.xpm",
		getenv("NSCDE_DATADIR") != NULL ?
		getenv("NSCDE_DATADIR") : "");
	p->clock_dial = fb_load_picture(path, size, size);
	if (p->clock_dial == NULL) {
		log_msg("pclock: cannot load %s", path);
	}
	p->clock_enabled = 1;
	p->clock_last = (long)time(NULL);
	log_msg("pclock: Btn1 clock at %d,%d %dx%d", p->clock_x,
		p->clock_y, p->clock_w, p->clock_h);
}

static void handle_fb_node(struct panel *p, struct fb_node *node)
{
	const char *id = node->id;

	if (strncmp(id, "Btn", 3) == 0) {
		int index = atoi(id + 3);

		if (index > 0) {
			log_msg("fvwmbuttons: click %s -> S%d", id, index);
			p->sub_index = index;
			open_subpanel(p, index);
		}
		return;
	}
	if (strcmp(id, "FpLock") == 0 || strcmp(id, "FpExit") == 0 ||
	    strcmp(id, "FpLite") == 0 || strcmp(id, "FpPGM") == 0) {
		int i;

		for (i = 0; i < p->fp.nbuttons; i++) {
			if (strcmp(p->fp.buttons[i].name, id) == 0) {
				log_msg("fvwmbuttons: %s action: %.80s", id,
					p->fp.buttons[i].command);
				exec_frontpanel_command(
					p->fp.buttons[i].command);
				return;
			}
		}
		log_msg("fvwmbuttons: %s has no actions entry", id);
		return;
	}
	log_msg("fvwmbuttons: click '%s'", id);
}

/* --- FrontPanel subpanels --------------------------------------------- */

static int button_subpanel_index(const char *name)
{
	const char *p = name;

	while (*p != '\0' && !isdigit((unsigned char)*p)) {
		p++;
	}
	return *p != '\0' ? atoi(p) : -1;
}

static void exec_frontpanel_command(const char *command)
{
	char work[1024];
	char *p;
	pid_t pid;

	if (command == NULL) {
		return;
	}
	snprintf(work, sizeof(work), "%s", command);
	p = work;
	while (isspace((unsigned char)*p)) {
		p++;
	}
	if (strncasecmp(p, "Exec exec ", 10) == 0) {
		p += 10;
	} else if (strncasecmp(p, "Exec ", 5) == 0) {
		p += 5;
	}
	if (*p == '\0') {
		return;
	}
	if (strncasecmp(p, "FVWM", 4) == 0 || p[0] == '$' ||
	    strncmp(p, "f_", 2) == 0 ||
	    strncasecmp(p, "SendToModule", 12) == 0 ||
	    strncasecmp(p, "Popup", 5) == 0 ||
	    strncasecmp(p, "Swallow", 7) == 0 ||
	    strstr(p, "$[") != NULL) {
		log_msg("frontpanel: command deferred (no fvwm): %.100s", p);
		return;
	}
	log_msg("frontpanel: exec: %.100s", p);
	pid = fork();
	if (pid == 0) {
		execl("/bin/sh", "sh", "-c", p, (char *)NULL);
		_exit(127);
	}
}

static void close_subpanel(struct panel *p)
{
	if (p->sub_subsurface != NULL) {
		wl_subsurface_destroy(p->sub_subsurface);
		p->sub_subsurface = NULL;
	}
	if (p->sub_surface != NULL) {
		wl_surface_destroy(p->sub_surface);
		p->sub_surface = NULL;
	}
	if (p->sub_buffer != NULL) {
		wl_buffer_destroy(p->sub_buffer);
		p->sub_buffer = NULL;
	}
	if (p->sub_pixels != NULL) {
		munmap(p->sub_pixels, p->sub_size);
		p->sub_pixels = NULL;
	}
	{
		int i;

		for (i = 0; i < FP_MAX_ENTRIES; i++) {
			if (p->sub_icons[i] != NULL) {
				cairo_surface_destroy(p->sub_icons[i]);
				p->sub_icons[i] = NULL;
			}
		}
	}
	p->sub_open = 0;
	p->sub_panel = NULL;
	p->nsub_rects = 0;
}

static void render_subpanel(struct panel *p)
{
	cairo_surface_t *image;
	cairo_t *cr;
	int stride = p->sub_w * 4;
	int i;

	if (p->sub_panel == NULL || p->sub_pixels == NULL) {
		return;
	}
	image = cairo_image_surface_create_for_data(p->sub_pixels,
		CAIRO_FORMAT_ARGB32, p->sub_w, p->sub_h, stride);
	cr = cairo_create(image);
	cairo_set_source_rgb(cr, 0x99 / 255.0, 0x99 / 255.0, 0x99 / 255.0);
	cairo_rectangle(cr, 0, 0, p->sub_w, p->sub_h);
	cairo_fill(cr);
	cairo_set_source_rgb(cr, 0xd2 / 255.0, 0xd2 / 255.0, 0xd3 / 255.0);
	cairo_rectangle(cr, 0, 0, p->sub_w, 2);
	cairo_fill(cr);
	cairo_set_source_rgb(cr, 0x4f / 255.0, 0x4f / 255.0, 0x50 / 255.0);
	cairo_rectangle(cr, 0, p->sub_h - 2, p->sub_w, 2);
	cairo_fill(cr);
	panel_text(cr, 8, 2, p->sub_w - 16, SUB_TITLE - 2,
		p->sub_panel->name, 0x000000, 10.0);
	p->nsub_rects = 0;
	for (i = 0; i < p->sub_panel->nentries; i++) {
		const struct fp_entry *e = &p->sub_panel->entries[i];
		int y = SUB_TITLE + 4 + i * SUB_ROW;

		if (y + SUB_ROW > p->sub_h - 4 ||
		    p->nsub_rects >= FP_MAX_ENTRIES) {
			break;
		}
		cairo_set_source_rgb(cr, 0x88 / 255.0, 0x88 / 255.0,
			0x88 / 255.0);
		cairo_rectangle(cr, 4, y + SUB_ROW - 1, p->sub_w - 8, 1);
		cairo_fill(cr);
		if (p->sub_icons[i] != NULL) {
			cairo_set_source_surface(cr, p->sub_icons[i], 8,
				y + (SUB_ROW - 18) / 2);
			cairo_paint(cr);
		}
		panel_text(cr, 32, y, p->sub_w - 40, SUB_ROW, e->title,
			0x000000, 9.0);
		p->sub_rects[p->nsub_rects].x = 0;
		p->sub_rects[p->nsub_rects].y = y;
		p->sub_rects[p->nsub_rects].w = p->sub_w;
		p->sub_rects[p->nsub_rects].h = SUB_ROW;
		p->sub_rects[p->nsub_rects].entry = i;
		p->nsub_rects++;
	}
	cairo_destroy(cr);
	cairo_surface_flush(image);
	cairo_surface_destroy(image);
}

static void open_subpanel(struct panel *p, int index)
{
	const struct fp_subpanel *sp = fp_subpanel_by_index(&p->fp, index);
	int x = 8;
	int i;

	if (!p->fp_loaded || sp == NULL) {
		log_msg("frontpanel: no subpanel S%d", index);
		return;
	}
	if (p->compositor == NULL || p->subcompositor == NULL ||
	    p->shm == NULL || p->panel_surface == NULL) {
		return;
	}
	close_subpanel(p);
	p->sub_panel = sp;
	p->sub_w = sp->width;
	if (p->sub_w < 140) {
		p->sub_w = 140;
	}
	if (p->sub_w > p->width) {
		p->sub_w = p->width;
	}
	p->sub_h = SUB_TITLE + (sp->nentries > 0 ? sp->nentries : 1) *
		SUB_ROW + 8;
	if (p->sub_h > 620) {
		p->sub_h = 620;
	}
	for (i = 0; i < p->fp.nbuttons; i++) {
		if (button_subpanel_index(p->fp.buttons[i].name) == index) {
			x = p->button_x[i];
			break;
		}
	}
	if (x + p->sub_w > p->width) {
		x = p->width - p->sub_w;
	}
	if (x < 0) {
		x = 0;
	}
	p->sub_surface = wl_compositor_create_surface(p->compositor);
	p->sub_subsurface = wl_subcompositor_get_subsurface(
		p->subcompositor, p->sub_surface, p->panel_surface);
	wl_subsurface_set_position(p->sub_subsurface, x, -p->sub_h + 2);
	wl_subsurface_set_desync(p->sub_subsurface);
	p->sub_buffer = make_buffer(p, p->sub_w, p->sub_h,
		&p->sub_pixels, &p->sub_size);
	if (p->sub_buffer == NULL) {
		log_msg("frontpanel: cannot allocate subpanel buffer");
		close_subpanel(p);
		return;
	}
	{
		int ei;

		for (ei = 0; ei < sp->nentries &&
		    ei < FP_MAX_ENTRIES; ei++) {
			const struct fp_entry *entry = &sp->entries[ei];
			GdkPixbuf *pb;
			char path[4096];

			if (entry->icon[0] == '\0' ||
			    strcmp(entry->icon, "__ICON8__") == 0) {
				continue;
			}
			if (resolve_icon_path(p, entry->icon, path,
			    sizeof(path)) != 0) {
				continue;
			}
			pb = gdk_pixbuf_new_from_file(path, NULL);
			if (pb == NULL) {
				continue;
			}
			p->sub_icons[ei] = pixbuf_to_surface(pb, 18);
			g_object_unref(pb);
		}
	}
	render_subpanel(p);
	wl_surface_attach(p->sub_surface, p->sub_buffer, 0, 0);
	wl_surface_damage_buffer(p->sub_surface, 0, 0, p->sub_w, p->sub_h);
	wl_surface_commit(p->sub_surface);
	wl_surface_commit(p->panel_surface);
	p->sub_open = 1;
	log_msg("frontpanel: subpanel S%d '%s' at %d,-%d size %dx%d "
		"(%d entries)", index, sp->name, x, p->sub_h - 2, p->sub_w,
		p->sub_h, sp->nentries);
}

static void click_sub_entry(struct panel *p, int entry)
{
	const struct fp_subpanel *sp = p->sub_panel;

	if (!p->sub_open || sp == NULL || entry < 0 || entry >= sp->nentries) {
		return;
	}
	log_msg("frontpanel: entry %d '%s': %.80s", entry,
		sp->entries[entry].title, sp->entries[entry].command);
	exec_frontpanel_command(sp->entries[entry].command);
	close_subpanel(p);
}

/* --- wayland listeners ------------------------------------------------ */

static void layer_configure(void *data,
	struct zwlr_layer_surface_v1 *surface, uint32_t serial,
	uint32_t width, uint32_t height)
{
	struct panel *p = data;

	zwlr_layer_surface_v1_ack_configure(surface, serial);
	if (width > 0) {
		p->width = (int)width;
	}
	if (height > 0) {
		p->height = (int)height;
	}
	p->configured = 1;
	log_msg("panel: configured %dx%d", p->width, p->height);
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *surface)
{
	struct panel *p = data;

	(void)surface;
	p->running = 0;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
	.configure = layer_configure,
	.closed = layer_closed,
};

static void handle_click(struct panel *p, struct wl_surface *surface,
	double x, double y)
{
	int i;

	if (p->sub_open && surface == p->sub_surface) {
		for (i = 0; i < p->nsub_rects; i++) {
			if (x >= p->sub_rects[i].x &&
			    x < p->sub_rects[i].x + p->sub_rects[i].w &&
			    y >= p->sub_rects[i].y &&
			    y < p->sub_rects[i].y + p->sub_rects[i].h) {
				click_sub_entry(p, p->sub_rects[i].entry);
				return;
			}
		}
		return;
	}
	if (surface != p->panel_surface) {
		return;
	}
	for (i = 0; i < p->napplets; i++) {
		struct applet_slot *slot = &p->applets[i];

		if (slot->core == NULL) {
			continue;
		}
		if (x >= slot->x && x < slot->x + slot->w &&
		    y >= slot->y && y < slot->y + slot->h) {
			if (fvwm_applet_click(slot->core,
			    (int)(x - slot->x), (int)(y - slot->y))) {
				log_msg("applet click '%s' at %d,%d",
					slot->name, (int)(x - slot->x),
					(int)(y - slot->y));
				draw_applet(p, slot);
				commit_applet(slot);
			}
			return;
		}
	}
	if (p->fb_loaded && p->fb_root != NULL) {
		struct fb_node *node = fb_hit_node(p->fb_root,
			(int)x - p->fb_x0, (int)y);

		if (node != NULL) {
			handle_fb_node(p, node);
			return;
		}
	}
	if (p->sni != NULL) {
		int n = sni_host_count(p->sni);

		for (i = 0; i < n; i++) {
			int tx = p->width - 8 - (i + 1) * 28;

			if (x >= tx && x < tx + 28 &&
			    y >= (PANEL_HEIGHT - 28) / 2 &&
			    y < (PANEL_HEIGHT + 28) / 2) {
				sni_host_activate(p->sni, i);
				return;
			}
		}
	}
	if (!p->fp_loaded) {
		return;
	}
	for (i = 0; i < p->fp.nbuttons; i++) {
		int bx = p->button_x[i];
		int y0 = (PANEL_HEIGHT - BUTTON_ICON) / 2;

		if (bx < 0) {
			continue;
		}
		if (x >= bx && x < bx + BUTTON_STEP && y >= y0 &&
		    y < y0 + BUTTON_ICON) {
			int index = button_subpanel_index(
				p->fp.buttons[i].name);

			log_msg("frontpanel: click '%s' -> S%d",
				p->fp.buttons[i].name, index);
			if (p->sub_open && p->sub_index == index) {
				close_subpanel(p);
			} else if (index > 0) {
				p->sub_index = index;
				open_subpanel(p, index);
			}
			return;
		}
	}
	if (p->sub_open) {
		close_subpanel(p);
	}
}

static void pointer_enter(void *data, struct wl_pointer *pointer,
	uint32_t serial, struct wl_surface *surface, wl_fixed_t sx,
	wl_fixed_t sy)
{
	struct panel *p = data;

	(void)pointer;
	(void)serial;
	p->pointer_surface = surface;
	p->pointer_x = wl_fixed_to_double(sx);
	p->pointer_y = wl_fixed_to_double(sy);
}

static void pointer_leave(void *data, struct wl_pointer *pointer,
	uint32_t serial, struct wl_surface *surface)
{
	struct panel *p = data;

	(void)pointer;
	(void)serial;
	(void)surface;
	p->pointer_surface = NULL;
}

static void pointer_motion(void *data, struct wl_pointer *pointer,
	uint32_t time, wl_fixed_t sx, wl_fixed_t sy)
{
	struct panel *p = data;

	(void)pointer;
	(void)time;
	p->pointer_x = wl_fixed_to_double(sx);
	p->pointer_y = wl_fixed_to_double(sy);
}

static void pointer_button(void *data, struct wl_pointer *pointer,
	uint32_t serial, uint32_t time, uint32_t button,
	uint32_t button_state)
{
	struct panel *p = data;

	(void)pointer;
	(void)serial;
	(void)time;
	if (button != 0x110 || /* BTN_LEFT */
	    button_state != WL_POINTER_BUTTON_STATE_PRESSED) {
		return;
	}
	handle_click(p, p->pointer_surface, p->pointer_x, p->pointer_y);
}

static void pointer_axis(void *data, struct wl_pointer *pointer,
	uint32_t time, uint32_t axis, wl_fixed_t value)
{
	(void)data;
	(void)pointer;
	(void)time;
	(void)axis;
	(void)value;
}

static void pointer_frame(void *data, struct wl_pointer *pointer)
{
	(void)data;
	(void)pointer;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer,
	uint32_t source)
{
	(void)data;
	(void)pointer;
	(void)source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer,
	uint32_t time, uint32_t axis)
{
	(void)data;
	(void)pointer;
	(void)time;
	(void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer,
	uint32_t axis, int32_t discrete)
{
	(void)data;
	(void)pointer;
	(void)axis;
	(void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = pointer_leave,
	.motion = pointer_motion,
	.button = pointer_button,
	.axis = pointer_axis,
	.frame = pointer_frame,
	.axis_source = pointer_axis_source,
	.axis_stop = pointer_axis_stop,
	.axis_discrete = pointer_axis_discrete,
};

static void seat_capabilities(void *data, struct wl_seat *seat,
	uint32_t caps)
{
	struct panel *p = data;

	if ((caps & WL_SEAT_CAPABILITY_POINTER) && p->pointer == NULL) {
		p->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(p->pointer, &pointer_listener, p);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) &&
	    p->pointer != NULL) {
		wl_pointer_destroy(p->pointer);
		p->pointer = NULL;
	}
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
	(void)data;
	(void)seat;
	(void)name;
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_capabilities,
	.name = seat_name,
};

static void registry_global(void *data, struct wl_registry *registry,
	uint32_t name, const char *interface, uint32_t version)
{
	struct panel *p = data;

	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		p->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, 4);
	} else if (strcmp(interface, wl_subcompositor_interface.name) == 0) {
		p->subcompositor = wl_registry_bind(registry, name,
			&wl_subcompositor_interface, 1);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		p->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, wl_seat_interface.name) == 0) {
		p->seat = wl_registry_bind(registry, name,
			&wl_seat_interface, 7);
		wl_seat_add_listener(p->seat, &seat_listener, p);
	} else if (strcmp(interface,
	    zwlr_layer_shell_v1_interface.name) == 0) {
		p->layer_shell = wl_registry_bind(registry, name,
			&zwlr_layer_shell_v1_interface,
			version >= 4 ? 4 : version);
	}
}

static void registry_global_remove(void *data, struct wl_registry *registry,
	uint32_t name)
{
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

/* --- main ------------------------------------------------------------- */

static const char *base_name(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash != NULL ? slash + 1 : path;
}

int main(int argc, char **argv)
{
	struct panel p;
	int sni_enabled = 0;
	const char *vendor = NULL;
	const char *frontpanel_path = NULL;
	const char *subpanels_path = NULL;
	const char *fvwmconf_path = NULL;
	struct pollfd pfd;
	int i;

	memset(&p, 0, sizeof(p));
	p.running = 1;
	p.autoexit_ms = -1;
	p.next_applet_x = 24;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--vendor") == 0 && i + 1 < argc) {
			vendor = argv[++i];
		} else if (strcmp(argv[i], "--applet") == 0 &&
		    i + 1 < argc) {
			struct applet_slot *slot;

			if (p.napplets >= MAX_APPLETS) {
				log_msg("too many applets (max %d)",
					MAX_APPLETS);
				return 1;
			}
			slot = &p.applets[p.napplets++];
			snprintf(slot->path, sizeof(slot->path), "%s",
				argv[++i]);
			snprintf(slot->name, sizeof(slot->name), "%s",
				base_name(slot->path));
			slot->x = -1;
			slot->y = 8;
		} else if (strcmp(argv[i], "--applet-args") == 0 &&
		    i + 1 < argc && p.napplets > 0) {
			snprintf(p.applets[p.napplets - 1].args,
				sizeof(p.applets[0].args), "%s", argv[++i]);
		} else if (strcmp(argv[i], "--applet-x") == 0 &&
		    i + 1 < argc && p.napplets > 0) {
			p.applets[p.napplets - 1].x = atoi(argv[++i]);
			p.applets[p.napplets - 1].explicit_x = 1;
		} else if (strcmp(argv[i], "--applet-y") == 0 &&
		    i + 1 < argc && p.napplets > 0) {
			p.applets[p.napplets - 1].y = atoi(argv[++i]);
			p.applets[p.napplets - 1].explicit_y = 1;
		} else if (strcmp(argv[i], "--applet-width") == 0 &&
		    i + 1 < argc && p.napplets > 0) {
			p.applets[p.napplets - 1].w = atoi(argv[++i]);
			p.applets[p.napplets - 1].explicit_w = 1;
		} else if (strcmp(argv[i], "--applet-height") == 0 &&
		    i + 1 < argc && p.napplets > 0) {
			p.applets[p.napplets - 1].h = atoi(argv[++i]);
			p.applets[p.napplets - 1].explicit_h = 1;
		} else if (strcmp(argv[i], "--frontpanel") == 0 &&
		    i + 1 < argc) {
			frontpanel_path = argv[++i];
		} else if (strcmp(argv[i], "--subpanels") == 0 &&
		    i + 1 < argc) {
			subpanels_path = argv[++i];
		} else if (strcmp(argv[i], "--sni") == 0) {
			sni_enabled = 1;
		} else if (strcmp(argv[i], "--fvwmconf") == 0 &&
		    i + 1 < argc) {
			fvwmconf_path = argv[++i];
		}
	}
	{
		const char *exit_ms = getenv("NSCDE_PANEL_AUTOEXIT_MS");
		const char *ac_ms = getenv("NSCDE_PANEL_AUTOCLICK_MS");
		const char *ac_btn = getenv("NSCDE_PANEL_AUTOCLICK_BTN");
		const char *ac_entry = getenv("NSCDE_PANEL_AUTOCLICK_ENTRY");

		if (exit_ms != NULL) {
			p.autoexit_ms = atoi(exit_ms);
		}
		{
			const char *ac_tray = getenv(
				"NSCDE_PANEL_AUTOCLICK_TRAY");
			const char *ac_applet = getenv(
				"NSCDE_PANEL_AUTOCLICK_APPLET");

			p.autoclick_tray = ac_tray != NULL ? atoi(ac_tray) :
				-1;
			p.autoclick_applet = ac_applet != NULL ?
				atoi(ac_applet) : -1;
		}
		p.autoclick_ms = ac_ms != NULL ? atoi(ac_ms) : 900;
		p.autoclick_btn = ac_btn != NULL ? atoi(ac_btn) : -1;
		p.autoclick_entry = ac_entry != NULL ? atoi(ac_entry) : -1;
	}
	if (vendor == NULL) {
		vendor = getenv("NSCDE_VENDOR");
	}
	if (vendor == NULL) {
		vendor = "vendor";
	}
	set_nscde_environment(vendor);
	load_theme(&p, vendor);

	p.sni_enabled = sni_enabled;
	if (sni_enabled) {
		if (sni_host_init(&p.sni, NULL, NULL) == 0) {
			log_msg("sni: tray host ready");
		} else {
			log_msg("sni: tray host unavailable");
		}
	}

	if (fvwmconf_path != NULL) {
		struct compat_config cfg;
		const char **lines = NULL;
		size_t n;

		memset(&cfg, 0, sizeof(cfg));
		{
			int ci;

			fb_set_colorset(1, 0xffffff, 0x999999, 0xd2d2d3,
				0x4f4f50);
			for (ci = 0; ci < 256; ci++) {
				if (p.colorsets[ci].defined) {
					fb_set_colorset(ci,
						p.colorsets[ci].fg,
						p.colorsets[ci].bg,
						p.colorsets[ci].hilite,
						p.colorsets[ci].shadow);
				}
			}
		}
		if (config_load(&cfg, vendor) == 0 &&
		    config_load_extra(&cfg, fvwmconf_path) == 0) {
			n = config_panel_lines(&cfg, &lines);
			if (fb_layout_build(lines, (int)n, 1280, 720,
			    &p.fb_root) == 0) {
				p.fb_loaded = 1;
				log_msg("fvwmbuttons: %dx%d, %d top-level "
					"node(s) from %s", p.fb_root->w,
					p.fb_root->h,
					p.fb_root->nchildren,
					fvwmconf_path);
			} else {
				log_msg("fvwmbuttons: cannot build layout");
			}
		} else {
			log_msg("fvwmbuttons: cannot load %s", fvwmconf_path);
		}
	}

	if (frontpanel_path != NULL) {
		char sub_default[4096];

		if (subpanels_path == NULL) {
			char *slash;

			snprintf(sub_default, sizeof(sub_default), "%s",
				frontpanel_path);
			slash = strrchr(sub_default, '/');
			if (slash != NULL) {
				snprintf(slash + 1,
					sizeof(sub_default) -
					(size_t)(slash + 1 - sub_default),
					"Subpanels.actions");
				subpanels_path = sub_default;
			}
		}
		if (!p.cfg_loaded && config_load(&p.cfg, vendor) == 0) {
			p.cfg_loaded = 1;
		}
		fp_config_load(&p.fp, frontpanel_path, subpanels_path);
		p.fp_loaded = 1;
		expand_fp_text(&p);
		log_msg("frontpanel: %d button(s), %d subpanel(s)",
			p.fp.nbuttons, p.fp.nsubpanels);
	}

	/* Build the runtime before touching Wayland: Init can fork helpers
	 * (getfont/date/getla1) and may quit (WSM without arguments). */
	for (i = 0; i < p.napplets; i++) {
		struct applet_slot *slot = &p.applets[i];

		slot->core = fvwm_applet_new(slot->path, slot->name,
			slot->args[0] != '\0' ? slot->args : NULL);
		if (slot->core == NULL) {
			log_msg("applet '%s': cannot load", slot->path);
			return 1;
		}
		apply_theme(&p, slot);
		if (!slot->explicit_w) {
			slot->w = fvwm_applet_width(slot->core);
		}
		if (!slot->explicit_h) {
			slot->h = fvwm_applet_height(slot->core);
		}
		if (slot->w <= 0) {
			slot->w = 1;
		}
		if (slot->h <= 0) {
			slot->h = 1;
		}
		if (slot->x < 0) {
			slot->x = p.next_applet_x;
			p.next_applet_x += slot->w + 16;
		}
		slot->init_rc = fvwm_applet_init(slot->core);
		if (slot->init_rc < 0) {
			log_msg("applet '%s': init failed", slot->name);
			return 1;
		}
	}
	if (p.fp_loaded) {
		/* Buttons start after the embedded applets so they never
		 * overlap the wl_subsurfaces. */
		p.button_origin_x = p.napplets > 0 ?
			p.next_applet_x + 8 : 8;
		preload_button_icons(&p);
	}

	p.display = wl_display_connect(NULL);
	if (p.display == NULL) {
		log_msg("cannot connect to Wayland display");
		return 1;
	}
	p.registry = wl_display_get_registry(p.display);
	wl_registry_add_listener(p.registry, &registry_listener, &p);
	wl_display_roundtrip(p.display);
	if (p.compositor == NULL || p.subcompositor == NULL ||
	    p.shm == NULL || p.layer_shell == NULL) {
		log_msg("missing compositor/subcompositor/shm/layer-shell");
		return 1;
	}

	p.panel_surface = wl_compositor_create_surface(p.compositor);
	p.layer_surface = zwlr_layer_shell_v1_get_layer_surface(p.layer_shell,
		p.panel_surface, NULL, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM,
		"nscde-panel");
	zwlr_layer_surface_v1_add_listener(p.layer_surface, &layer_listener,
		&p);
	zwlr_layer_surface_v1_set_size(p.layer_surface, 0, PANEL_HEIGHT);
	zwlr_layer_surface_v1_set_anchor(p.layer_surface,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
	zwlr_layer_surface_v1_set_exclusive_zone(p.layer_surface,
		PANEL_HEIGHT);
	wl_surface_commit(p.panel_surface);

	while (!p.configured && p.running) {
		if (wl_display_dispatch(p.display) < 0) {
			return 1;
		}
	}
	if (!p.running) {
		return 0;
	}

	if (p.fb_loaded && p.fb_root != NULL) {
		p.fb_x0 = (p.width - p.fb_root->w) / 2;
		if (p.fb_x0 < 0) {
			p.fb_x0 = 0;
		}
		place_applets_fb(&p);
		setup_clock(&p);
	}

	/* panel background */
	p.panel_buffer = make_buffer(&p, p.width, p.height, &p.panel_pixels,
		&p.panel_size);
	if (p.panel_buffer == NULL) {
		log_msg("cannot allocate panel buffer");
		return 1;
	}
	draw_panel(&p);
	wl_surface_attach(p.panel_surface, p.panel_buffer, 0, 0);
	wl_surface_damage_buffer(p.panel_surface, 0, 0, p.width, p.height);
	wl_surface_commit(p.panel_surface);

	/* applets as subsurfaces of the same client */
	for (i = 0; i < p.napplets; i++) {
		struct applet_slot *slot = &p.applets[i];

		slot->surface = wl_compositor_create_surface(p.compositor);
		slot->subsurface = wl_subcompositor_get_subsurface(
			p.subcompositor, slot->surface, p.panel_surface);
		wl_subsurface_set_position(slot->subsurface, slot->x,
			slot->y);
		wl_subsurface_set_desync(slot->subsurface);
		slot->buffer = make_buffer(&p, slot->w, slot->h,
			&slot->pixels, &slot->size);
		if (slot->buffer == NULL) {
			log_msg("cannot allocate applet buffer");
			return 1;
		}
		draw_applet(&p, slot);
		commit_applet(slot);
		log_msg("applet: embedded via wl_subsurface at %d,%d "
			"size %dx%d", slot->x, slot->y, slot->w, slot->h);
	}
	/* subsurface position is double-buffered on the parent surface */
	wl_surface_commit(p.panel_surface);

	p.started_ms = now_ms();
	pfd.fd = wl_display_get_fd(p.display);
	pfd.events = POLLIN;
	while (p.running) {
		int timeout = 200;
		int rc;
		long now;

		if (p.autoexit_ms > 0) {
			long elapsed = now_ms() - p.started_ms;

			if (elapsed >= p.autoexit_ms) {
				log_msg("autoexit after %ld ms", elapsed);
				break;
			}
			if (p.autoexit_ms - elapsed < timeout) {
				timeout = (int)(p.autoexit_ms - elapsed);
			}
		}
		now = now_ms();
		if (p.clock_enabled) {
			long sec = (long)time(NULL);

			if (sec != p.clock_last) {
				p.clock_last = sec;
				refresh_panel(&p);
			}
		}
		if (p.sni != NULL) {
			sni_host_iterate(p.sni);
			if (sni_host_take_dirty(p.sni)) {
				refresh_panel(&p);
			}
		}
		if (p.sni != NULL && p.autoclick_tray >= 0 &&
		    sni_host_count(p.sni) > p.autoclick_tray) {
			if (p.tray_item_seen == 0) {
				p.tray_item_seen = now;
			} else if (now - p.tray_item_seen >= 400) {
				log_msg("sni: autoclick tray %d",
					p.autoclick_tray);
				sni_host_activate(p.sni, p.autoclick_tray);
				p.autoclick_tray = -1;
			}
		}
		if (p.autoclick_applet >= 0 && !p.autoclick_applet_done &&
		    now - p.started_ms >= p.autoclick_ms &&
		    p.autoclick_applet < p.napplets) {
			struct applet_slot *slot =
				&p.applets[p.autoclick_applet];

			p.autoclick_applet_done = 1;
			if (slot->core != NULL &&
			    fvwm_applet_click(slot->core, slot->w / 2,
			    slot->h / 2)) {
				log_msg("applet autoclick slot %d '%s'",
					p.autoclick_applet, slot->name);
				draw_applet(&p, slot);
				commit_applet(slot);
			}
		}
		if (p.fp_loaded && !p.autoclick_done &&
		    p.autoclick_btn > 0 &&
		    now - p.started_ms >= p.autoclick_ms) {
			log_msg("frontpanel: autoclick button %d",
				p.autoclick_btn);
			p.autoclick_done = 1;
			p.sub_index = p.autoclick_btn;
			open_subpanel(&p, p.autoclick_btn);
			if (p.sub_open) {
				p.autoclick_entry_at = now + 400;
			}
		}
		if (p.sub_open && p.autoclick_entry >= 0 &&
		    p.autoclick_entry_at > 0 && now >= p.autoclick_entry_at) {
			int entry = p.autoclick_entry;

			p.autoclick_entry = -1;
			p.autoclick_entry_at = 0;
			click_sub_entry(&p, entry);
		}
		for (i = 0; i < p.napplets; i++) {
			if (fvwm_applet_tick(p.applets[i].core, now)) {
				draw_applet(&p, &p.applets[i]);
				commit_applet(&p.applets[i]);
			}
		}
		wl_display_flush(p.display);
		rc = poll(&pfd, 1, timeout);
		if (rc < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		if (rc > 0 && (pfd.revents & POLLIN)) {
			if (wl_display_dispatch(p.display) < 0) {
				break;
			}
		}
	}

	for (i = 0; i < p.napplets; i++) {
		fvwm_applet_free(p.applets[i].core);
	}
	if (p.sni != NULL) {
		sni_host_destroy(p.sni);
	}
	if (p.layer_surface != NULL) {
		zwlr_layer_surface_v1_destroy(p.layer_surface);
	}
	wl_display_disconnect(p.display);
	return 0;
}
