/*
 * nscde-paneld — FrontPanel host (Phase 3, C1 embedding proof).
 *
 * Creates a wlr-layer-shell bottom panel (79 px exclusive zone) and
 * embeds an FvwmScript applet **in the same Wayland client** as a
 * wl_subsurface. Cross-client window embedding does not exist in the
 * Wayland protocol; in-process subsurfaces are the C1 architecture from
 * docs/fvwmscript-compat-evaluation.md.
 *
 * The applet is parsed with the vendored fvwm3 grammar (compat-parser).
 * Phase 3 step 1 renders the applet's declared widgets; applet Init
 * execution (date strings, WSM state) comes with the shared runtime
 * extraction in the next step.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _GNU_SOURCE

#include <cairo/cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/memfd.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "parser-entry.h"
#include "types.h"

extern TabObj *tabobj;
extern int nbobj;
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define PANEL_HEIGHT 79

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

	struct wl_surface *applet_surface;
	struct wl_subsurface *applet_subsurface;
	struct wl_buffer *applet_buffer;
	void *applet_pixels;
	size_t applet_size;
	int applet_w;
	int applet_h;
	int applet_x;
	int applet_y;
	int applet_widgets;
	int applet_parsed;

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

/* --- drawing ---------------------------------------------------------- */

static void set_color(cairo_t *cr, unsigned long rgb)
{
	cairo_set_source_rgb(cr,
		((rgb >> 16) & 0xff) / 255.0,
		((rgb >> 8) & 0xff) / 255.0,
		(rgb & 0xff) / 255.0);
}

static void draw_text(cairo_t *cr, int x, int y, int w, int h,
	const char *text, unsigned long color)
{
	PangoLayout *layout;
	PangoFontDescription *font;
	int tw;
	int th;

	if (text == NULL || *text == '\0') {
		return;
	}
	layout = pango_cairo_create_layout(cr);
	font = pango_font_description_from_string("sans 10");
	pango_layout_set_font_description(layout, font);
	pango_layout_set_text(layout, text, -1);
	pango_layout_get_pixel_size(layout, &tw, &th);
	set_color(cr, color);
	cairo_move_to(cr, x, y + (h - th) / 2.0);
	pango_cairo_show_layout(cr, layout);
	pango_font_description_free(font);
	g_object_unref(layout);
	(void)w;
	(void)tw;
}

static unsigned long contrast_text_color(void)
{
	return 0x000000;
}

static void draw_panel(struct panel *p)
{
	cairo_surface_t *image;
	cairo_t *cr;
	int stride = p->width * 4;

	image = cairo_image_surface_create_for_data(p->panel_pixels,
		CAIRO_FORMAT_ARGB32, p->width, p->height, stride);
	cr = cairo_create(image);
	/* CDE Face colour */
	set_color(cr, 0x999999);
	cairo_rectangle(cr, 0, 0, p->width, p->height);
	cairo_fill(cr);
	/* top highlight and bottom shadow */
	set_color(cr, 0xd2d2d3);
	cairo_rectangle(cr, 0, 0, p->width, 2);
	cairo_fill(cr);
	set_color(cr, 0x4f4f50);
	cairo_rectangle(cr, 0, p->height - 2, p->width, 2);
	cairo_fill(cr);
	cairo_destroy(cr);
	cairo_surface_flush(image);
	cairo_surface_destroy(image);
}

static void draw_applet(struct panel *p)
{
	cairo_surface_t *image;
	cairo_t *cr;
	int stride = p->applet_w * 4;
	int i;

	image = cairo_image_surface_create_for_data(p->applet_pixels,
		CAIRO_FORMAT_ARGB32, p->applet_w, p->applet_h, stride);
	cr = cairo_create(image);
	set_color(cr, 0x999999);
	cairo_rectangle(cr, 0, 0, p->applet_w, p->applet_h);
	cairo_fill(cr);
	if (!p->applet_parsed || tabobj == NULL) {
		cairo_destroy(cr);
		cairo_surface_flush(image);
		cairo_surface_destroy(image);
		return;
	}
	for (i = 0; i <= nbobj && i < 128; i++) {
		MyObject *obj = &(*tabobj)[i];
		int x = obj->x;
		int y = obj->y;
		int w = obj->width > 0 ? obj->width : 1;
		int h = obj->height > 0 ? obj->height : 1;

		if (obj->type != NULL &&
		    strcasecmp(obj->type, "Rectangle") == 0) {
			set_color(cr, 0x4f4f50);
			cairo_rectangle(cr, x, y, w, h > 2 ? 1 : h);
			cairo_fill(cr);
			continue;
		}
		if (obj->title != NULL) {
			draw_text(cr, x + 2, y, w - 4, h, obj->title,
				contrast_text_color());
		}
	}
	cairo_destroy(cr);
	cairo_surface_flush(image);
	cairo_surface_destroy(image);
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

int main(int argc, char **argv)
{
	struct panel p;
	const char *applet_path = NULL;
	struct pollfd pfd;
	int i;

	memset(&p, 0, sizeof(p));
	p.running = 1;
	p.autoexit_ms = -1;
	p.applet_x = 24;
	p.applet_y = 8;
	p.applet_w = 120;
	p.applet_h = 48;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--applet") == 0 && i + 1 < argc) {
			applet_path = argv[++i];
		} else if (strcmp(argv[i], "--applet-x") == 0 && i + 1 < argc) {
			p.applet_x = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--applet-y") == 0 && i + 1 < argc) {
			p.applet_y = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--applet-width") == 0 &&
		    i + 1 < argc) {
			p.applet_w = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--applet-height") == 0 &&
		    i + 1 < argc) {
			p.applet_h = atoi(argv[++i]);
		}
	}
	{
		const char *exit_ms = getenv("NSCDE_PANEL_AUTOEXIT_MS");

		if (exit_ms != NULL) {
			p.autoexit_ms = atoi(exit_ms);
		}
	}

	if (applet_path != NULL) {
		struct compat_parse_result res;

		if (compat_parse_script(applet_path, "applet", &res) == 0) {
			p.applet_parsed = 1;
			p.applet_widgets = res.objects;
			if (res.width > 0) {
				p.applet_w = res.width;
			}
			if (res.height > 0) {
				p.applet_h = res.height;
			}
			log_msg("applet: parsed '%s' %dx%d, %d widget(s)",
				res.title, res.width, res.height,
				res.objects);
		} else {
			log_msg("applet: cannot parse %s", applet_path);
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

	/* applet as a subsurface of the same client */
	p.applet_surface = wl_compositor_create_surface(p.compositor);
	p.applet_subsurface = wl_subcompositor_get_subsurface(
		p.subcompositor, p.applet_surface, p.panel_surface);
	wl_subsurface_set_position(p.applet_subsurface, p.applet_x,
		p.applet_y);
	wl_subsurface_set_desync(p.applet_subsurface);
	p.applet_buffer = make_buffer(&p, p.applet_w, p.applet_h,
		&p.applet_pixels, &p.applet_size);
	if (p.applet_buffer == NULL) {
		log_msg("cannot allocate applet buffer");
		return 1;
	}
	draw_applet(&p);
	wl_surface_attach(p.applet_surface, p.applet_buffer, 0, 0);
	wl_surface_damage_buffer(p.applet_surface, 0, 0, p.applet_w,
		p.applet_h);
	wl_surface_commit(p.applet_surface);
	/* subsurface position is double-buffered on the parent surface */
	wl_surface_commit(p.panel_surface);
	log_msg("applet: embedded via wl_subsurface at %d,%d size %dx%d",
		p.applet_x, p.applet_y, p.applet_w, p.applet_h);

	p.started_ms = now_ms();
	pfd.fd = wl_display_get_fd(p.display);
	pfd.events = POLLIN;
	while (p.running) {
		int timeout = 500;
		int rc;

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

	if (p.layer_surface != NULL) {
		zwlr_layer_surface_v1_destroy(p.layer_surface);
	}
	wl_display_disconnect(p.display);
	return 0;
}
