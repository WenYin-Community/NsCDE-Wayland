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
#include <errno.h>
#include <fcntl.h>
#include <linux/memfd.h>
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

#include "fvwmscript-core.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define PANEL_HEIGHT 79
#define MAX_APPLETS 4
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
		"%s/nscde/data/icons", vendor);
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

static void draw_panel(struct panel *p)
{
	cairo_surface_t *image;
	cairo_t *cr;
	int stride = p->width * 4;

	image = cairo_image_surface_create_for_data(p->panel_pixels,
		CAIRO_FORMAT_ARGB32, p->width, p->height, stride);
	cr = cairo_create(image);
	/* CDE Face colour */
	cairo_set_source_rgb(cr, 0x99 / 255.0, 0x99 / 255.0, 0x99 / 255.0);
	cairo_rectangle(cr, 0, 0, p->width, p->height);
	cairo_fill(cr);
	/* top highlight and bottom shadow */
	cairo_set_source_rgb(cr, 0xd2 / 255.0, 0xd2 / 255.0, 0xd3 / 255.0);
	cairo_rectangle(cr, 0, 0, p->width, 2);
	cairo_fill(cr);
	cairo_set_source_rgb(cr, 0x4f / 255.0, 0x4f / 255.0, 0x50 / 255.0);
	cairo_rectangle(cr, 0, p->height - 2, p->width, 2);
	cairo_fill(cr);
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
	const char *vendor = NULL;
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
		}
	}
	{
		const char *exit_ms = getenv("NSCDE_PANEL_AUTOEXIT_MS");

		if (exit_ms != NULL) {
			p.autoexit_ms = atoi(exit_ms);
		}
	}
	if (vendor == NULL) {
		vendor = getenv("NSCDE_VENDOR");
	}
	if (vendor == NULL) {
		vendor = "vendor";
	}
	set_nscde_environment(vendor);
	load_theme(&p, vendor);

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
	if (p.layer_surface != NULL) {
		zwlr_layer_surface_v1_destroy(p.layer_surface);
	}
	wl_display_disconnect(p.display);
	return 0;
}
