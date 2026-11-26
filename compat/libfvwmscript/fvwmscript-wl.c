/*
 * fvwmscript-wl — Wayland-native FvwmScript frontend (Phase 0 PoC).
 *
 * Speaks the classic fvwm module protocol on the inherited pipe fds so
 * compatd can drive it exactly like FVWM drove the original module.
 * Renders its window natively with wayland-client + cairo + Pango.
 *
 * PoC scope (Phase 0 acceptance):
 *   - module handshake: SET_MASK, Send_ConfigInfo "*FvwmScript",
 *     Send_WindowList, M_END_CONFIG_INFO, NOP FINISHED STARTUP
 *   - script subset: WindowTitle/WindowSize/Colorset, Widget N with
 *     Position/Size/Type PushButton/Title, SingleClic -> Do {command}
 *   - pointer click sends the Do{} command back to compatd
 *   - NSCDE_POC_AUTOCLICK=1 auto-fires the command once (headless tests)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _GNU_SOURCE

#include <cairo/cairo.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <linux/memfd.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "compat-proto.h"
#include "xdg-shell-client-protocol.h"

#define MAX_BUTTONS 8
#define MAX_COMMANDS 8

struct colorset {
	int defined;
	unsigned long fg;
	unsigned long bg;
	unsigned long hilite;
	unsigned long shadow;
};

struct button {
	int x;
	int y;
	int w;
	int h;
	char title[256];
};

struct script {
	char title[256];
	int width;
	int height;
	int colorset;
	int nbuttons;
	struct button buttons[MAX_BUTTONS];
	char commands[MAX_COMMANDS][2048];
	int ncommands;
	int pressed_button;
};

struct state {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct wl_seat *seat;
	struct wl_pointer *pointer;

	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;

	struct wl_buffer *buffer;
	void *pixels;
	size_t pixels_size;
	int width;
	int height;
	int configured;
	int running;

	/* module side */
	int to_fvwm;
	int from_fvwm;
	unsigned long window_context;
	struct script script;
	struct colorset colorsets[256];
	int default_colorset;
	char default_font[256];
	char image_path[4096];

	/* input */
	double pointer_x;
	double pointer_y;

	/* autotrigger (headless tests) */
	int autotrigger_ms;
	long started_ms;
};

/* --- small utilities -------------------------------------------------- */

static void log_msg(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "fvwmscript-wl: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static char *trim(char *s)
{
	char *end;

	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
		s++;
	}
	end = s + strlen(s);
	while (end > s && (end[-1] == ' ' || end[-1] == '\t' ||
	    end[-1] == '\r' || end[-1] == '\n')) {
		*--end = '\0';
	}
	return s;
}

static void set_color(cairo_t *cr, unsigned long rgb)
{
	cairo_set_source_rgb(cr,
		((rgb >> 16) & 0xff) / 255.0,
		((rgb >> 8) & 0xff) / 255.0,
		(rgb & 0xff) / 255.0);
}

/* --- script parsing --------------------------------------------------- */

static int extract_braced(const char *start, const char *end_marker,
	char *out, size_t outsz)
{
	const char *open = strchr(start, '{');
	const char *close;
	size_t len;

	if (open == NULL || (end_marker != NULL && open > end_marker)) {
		return -1;
	}
	close = strchr(open, '}');
	if (close == NULL) {
		return -1;
	}
	len = (size_t)(close - open - 1);
	if (len >= outsz) {
		len = outsz - 1;
	}
	memcpy(out, open + 1, len);
	out[len] = '\0';
	return 0;
}

static void parse_script(const char *path, struct script *sc)
{
	FILE *fp = fopen(path, "r");
	char line[4096];
	int current_button = -1;

	memset(sc, 0, sizeof(*sc));
	sc->width = 200;
	sc->height = 80;
	sc->colorset = -1;
	sc->pressed_button = -1;

	if (fp == NULL) {
		log_msg("cannot open script %s: %s", path, strerror(errno));
		return;
	}
	while (fgets(line, sizeof(line), fp) != NULL) {
		char *p = trim(line);

		if (*p == '\0' || *p == '#') {
			continue;
		}
		if (strncasecmp(p, "WindowTitle", 11) == 0 &&
		    isspace((unsigned char)p[11])) {
			char value[256];

			extract_braced(p + 11, NULL, value, sizeof(value));
			snprintf(sc->title, sizeof(sc->title), "%s", value);
			continue;
		}
		if (strncasecmp(p, "WindowSize", 10) == 0) {
			sscanf(p + 10, "%d %d", &sc->width, &sc->height);
			continue;
		}
		if (strncasecmp(p, "Colorset", 8) == 0 &&
		    isdigit((unsigned char)p[8])) {
			sc->colorset = atoi(p + 8);
			continue;
		}
		if (strncasecmp(p, "Widget", 6) == 0 &&
		    isspace((unsigned char)p[6])) {
			int index = atoi(p + 6);
			if (index >= 1 && sc->nbuttons < MAX_BUTTONS) {
				current_button = sc->nbuttons++;
				sc->buttons[current_button].x = 8;
				sc->buttons[current_button].y = 8;
				sc->buttons[current_button].w = sc->width - 16;
				sc->buttons[current_button].h = sc->height - 16;
			}
			continue;
		}
		if (current_button >= 0) {
			struct button *b = &sc->buttons[current_button];

			if (strncasecmp(p, "Position", 8) == 0) {
				sscanf(p + 8, "%d %d", &b->x, &b->y);
				continue;
			}
			if (strncasecmp(p, "Size", 4) == 0) {
				sscanf(p + 4, "%d %d", &b->w, &b->h);
				continue;
			}
			if (strncasecmp(p, "Title", 5) == 0 &&
			    isspace((unsigned char)p[5])) {
				char value[256];

				extract_braced(p + 5, NULL, value, sizeof(value));
				snprintf(b->title, sizeof(b->title), "%s", value);
				continue;
			}
		}
	}
	fclose(fp);

	/* Collect Do {} actions following the SingleClic event label. */
	{
		FILE *fp2 = fopen(path, "r");
		char *text;
		long size;
		const char *cursor;

		if (fp2 == NULL) {
			return;
		}
		fseek(fp2, 0, SEEK_END);
		size = ftell(fp2);
		fseek(fp2, 0, SEEK_SET);
		text = calloc((size_t)size + 1, 1);
		if (text == NULL) {
			fclose(fp2);
			return;
		}
		if (fread(text, 1, (size_t)size, fp2) != (size_t)size) {
			free(text);
			fclose(fp2);
			return;
		}
		fclose(fp2);

		cursor = strcasestr(text, "SingleClic");
		if (cursor != NULL) {
			const char *scan = cursor + 10;
			while ((scan = strstr(scan, "Do")) != NULL &&
			    sc->ncommands < MAX_COMMANDS) {
				char cmd[2048];

				if (extract_braced(scan, NULL, cmd, sizeof(cmd))
				    == 0) {
					char *t = trim(cmd);
					if (*t != '\0') {
						snprintf(sc->commands[sc->ncommands],
							sizeof(sc->commands[0]), "%s", t);
						sc->ncommands++;
					}
				}
				scan += 2;
			}
		}
		free(text);
	}
}

/* --- wayland buffer --------------------------------------------------- */

static int create_shm_file(size_t size)
{
	int fd = memfd_create("fvwmscript-wl", MFD_CLOEXEC);
	if (fd < 0) {
		fd = shm_open("/fvwmscript-wl", O_CREAT | O_RDWR | O_EXCL, 0600);
		if (fd >= 0) {
			shm_unlink("/fvwmscript-wl");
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

static void destroy_buffer(struct state *s)
{
	if (s->buffer != NULL) {
		wl_buffer_destroy(s->buffer);
		s->buffer = NULL;
	}
	if (s->pixels != NULL) {
		munmap(s->pixels, s->pixels_size);
		s->pixels = NULL;
		s->pixels_size = 0;
	}
}

/* --- colorset lookup -------------------------------------------------- */

static struct colorset *active_colorset(struct state *s)
{
	int cs = s->script.colorset >= 0 ?
		s->script.colorset : s->default_colorset;
	static struct colorset fallback = {
		1, 0x000000, 0x999999, 0xd2d2d3, 0x4f4f50
	};

	if (cs >= 0 && cs < 256 && s->colorsets[cs].defined) {
		return &s->colorsets[cs];
	}
	return &fallback;
}

/* --- drawing ---------------------------------------------------------- */

static void draw_bevel(cairo_t *cr, int x, int y, int w, int h,
	int pressed, unsigned long surface, unsigned long hi, unsigned long sh)
{
	/* face */
	set_color(cr, surface);
	cairo_rectangle(cr, x, y, w, h);
	cairo_fill(cr);
	/* borders */
	set_color(cr, pressed ? sh : hi);
	cairo_rectangle(cr, x, y, w, 2);
	cairo_fill(cr);
	cairo_rectangle(cr, x, y, 2, h);
	cairo_fill(cr);
	set_color(cr, pressed ? hi : sh);
	cairo_rectangle(cr, x, y + h - 2, w, 2);
	cairo_fill(cr);
	cairo_rectangle(cr, x + w - 2, y, 2, h);
	cairo_fill(cr);
}

static void draw_frame(struct state *s, cairo_t *cr)
{
	struct colorset *cs = active_colorset(s);
	struct script *sc = &s->script;
	int i;

	set_color(cr, cs->bg);
	cairo_rectangle(cr, 0, 0, s->width, s->height);
	cairo_fill(cr);

	for (i = 0; i < sc->nbuttons; i++) {
		struct button *b = &sc->buttons[i];
		int pressed = (sc->pressed_button == i + 1);

		draw_bevel(cr, b->x, b->y, b->w, b->h, pressed,
			cs->bg, cs->hilite, cs->shadow);

		if (b->title[0] != '\0') {
			PangoLayout *layout = pango_cairo_create_layout(cr);
			PangoFontDescription *font;
			int tw;
			int th;

			font = pango_font_description_from_string(
				"sans 11");
			pango_layout_set_font_description(layout, font);
			pango_layout_set_text(layout, b->title, -1);
			pango_layout_get_pixel_size(layout, &tw, &th);
			set_color(cr, cs->fg);
			cairo_move_to(cr, b->x + (b->w - tw) / 2.0,
				b->y + (b->h - th) / 2.0);
			pango_cairo_show_layout(cr, layout);
			pango_font_description_free(font);
			g_object_unref(layout);
		}
	}
}

static void render(struct state *s)
{
	struct wl_shm_pool *pool;
	int stride = s->width * 4;
	size_t size = (size_t)stride * s->height;
	int fd;
	cairo_surface_t *image;
	cairo_t *cr;

	destroy_buffer(s);
	fd = create_shm_file(size);
	if (fd < 0) {
		log_msg("cannot create shm buffer: %s", strerror(errno));
		return;
	}
	s->pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (s->pixels == MAP_FAILED) {
		log_msg("mmap failed: %s", strerror(errno));
		close(fd);
		s->pixels = NULL;
		return;
	}
	s->pixels_size = size;

	pool = wl_shm_create_pool(s->shm, fd, (int32_t)size);
	s->buffer = wl_shm_pool_create_buffer(pool, 0, s->width, s->height,
		stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);

	image = cairo_image_surface_create_for_data(s->pixels,
		CAIRO_FORMAT_ARGB32, s->width, s->height, stride);
	cr = cairo_create(image);
	draw_frame(s, cr);
	cairo_destroy(cr);
	cairo_surface_flush(image);
	cairo_surface_destroy(image);
}

static void commit_frame(struct state *s)
{
	if (!s->configured || s->width <= 0 || s->height <= 0) {
		return;
	}
	render(s);
	if (s->buffer == NULL) {
		return;
	}
	wl_surface_attach(s->surface, s->buffer, 0, 0);
	wl_surface_damage_buffer(s->surface, 0, 0, s->width, s->height);
	wl_surface_commit(s->surface);
}

/* --- module output ---------------------------------------------------- */

static void send_command(struct state *s)
{
	int i;

	if (s->script.ncommands == 0) {
		log_msg("no SingleClic command parsed");
		return;
	}
	for (i = 0; i < s->script.ncommands; i++) {
		log_msg("sending: %s", s->script.commands[i]);
		if (compat_send_text(s->to_fvwm, s->script.commands[i],
		    s->window_context) < 0) {
			log_msg("cannot write to compatd");
		}
	}
}

/* --- xdg shell -------------------------------------------------------- */

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base,
	uint32_t serial)
{
	(void)data;
	xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
	.ping = wm_base_ping,
};

static void xdg_surface_configure(void *data, struct xdg_surface *surface,
	uint32_t serial)
{
	struct state *s = data;

	xdg_surface_ack_configure(surface, serial);
	commit_frame(s);
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = xdg_surface_configure,
};

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel,
	int32_t width, int32_t height, struct wl_array *states)
{
	struct state *s = data;

	(void)toplevel;
	(void)states;
	if (width > 0 && height > 0 &&
	    (width != s->width || height != s->height)) {
		s->width = width;
		s->height = height;
	}
	s->configured = 1;
}

static void toplevel_configure_bounds(void *data,
	struct xdg_toplevel *toplevel, int32_t width, int32_t height)
{
	(void)data;
	(void)toplevel;
	(void)width;
	(void)height;
}

static void toplevel_wm_capabilities(void *data,
	struct xdg_toplevel *toplevel, struct wl_array *capabilities)
{
	(void)data;
	(void)toplevel;
	(void)capabilities;
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel)
{
	struct state *s = data;

	(void)toplevel;
	s->running = 0;
}

static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = toplevel_configure,
	.close = toplevel_close,
	.configure_bounds = toplevel_configure_bounds,
	.wm_capabilities = toplevel_wm_capabilities,
};

/* --- pointer ---------------------------------------------------------- */

static void pointer_enter(void *data, struct wl_pointer *pointer,
	uint32_t serial, struct wl_surface *surface, wl_fixed_t sx,
	wl_fixed_t sy)
{
	struct state *s = data;

	(void)pointer;
	(void)serial;
	(void)surface;
	s->pointer_x = wl_fixed_to_double(sx);
	s->pointer_y = wl_fixed_to_double(sy);
}

static void pointer_leave(void *data, struct wl_pointer *pointer,
	uint32_t serial, struct wl_surface *surface)
{
	(void)data;
	(void)pointer;
	(void)serial;
	(void)surface;
}

static void pointer_motion(void *data, struct wl_pointer *pointer,
	uint32_t time, wl_fixed_t sx, wl_fixed_t sy)
{
	struct state *s = data;

	(void)pointer;
	(void)time;
	s->pointer_x = wl_fixed_to_double(sx);
	s->pointer_y = wl_fixed_to_double(sy);
}

static void pointer_button(void *data, struct wl_pointer *pointer,
	uint32_t serial, uint32_t time, uint32_t button, uint32_t button_state)
{
	struct state *s = data;
	struct script *sc = &s->script;
	int i;

	(void)pointer;
	(void)serial;
	(void)time;
	if (button != 0x110) { /* BTN_LEFT */
		return;
	}
	if (button_state == WL_POINTER_BUTTON_STATE_PRESSED) {
		for (i = 0; i < sc->nbuttons; i++) {
			struct button *b = &sc->buttons[i];
			if (s->pointer_x >= b->x && s->pointer_x < b->x + b->w &&
			    s->pointer_y >= b->y &&
			    s->pointer_y < b->y + b->h) {
				sc->pressed_button = i + 1;
				commit_frame(s);
				send_command(s);
				break;
			}
		}
	} else {
		sc->pressed_button = -1;
		commit_frame(s);
	}
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
	uint32_t axis, wl_fixed_t value)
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

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps)
{
	struct state *s = data;

	if ((caps & WL_SEAT_CAPABILITY_POINTER) && s->pointer == NULL) {
		s->pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(s->pointer, &pointer_listener, s);
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) &&
	    s->pointer != NULL) {
		wl_pointer_destroy(s->pointer);
		s->pointer = NULL;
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

/* --- registry --------------------------------------------------------- */

static void registry_global(void *data, struct wl_registry *registry,
	uint32_t name, const char *interface, uint32_t version)
{
	struct state *s = data;

	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		s->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		s->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		s->wm_base = wl_registry_bind(registry, name,
			&xdg_wm_base_interface, version >= 4 ? 4 : version);
		xdg_wm_base_add_listener(s->wm_base, &wm_base_listener, s);
	} else if (strcmp(interface, wl_seat_interface.name) == 0) {
		s->seat = wl_registry_bind(registry, name, &wl_seat_interface,
			version >= 5 ? 5 : version);
		wl_seat_add_listener(s->seat, &seat_listener, s);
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

/* --- module handshake ------------------------------------------------- */

static void module_handshake(struct state *s, const char *script_path)
{
	unsigned long mask;
	struct compat_packet pkt;

	mask = COMPAT_M_NEW_DESK | COMPAT_M_END_WINDOWLIST | COMPAT_M_STRING |
		COMPAT_M_MAP | COMPAT_M_RES_NAME | COMPAT_M_RES_CLASS |
		COMPAT_M_CONFIG_INFO | COMPAT_M_END_CONFIG_INFO |
		COMPAT_M_WINDOW_NAME | COMPAT_M_SENDCONFIG;
	compat_send_mask(s->to_fvwm, mask);
	compat_send_mask(s->to_fvwm, COMPAT_MX_PROPERTY_CHANGE);
	compat_request_config(s->to_fvwm, "*FvwmScript");

	while (compat_read_packet(s->from_fvwm, &pkt) == 0) {
		const char *text;

		if (pkt.type == COMPAT_M_END_CONFIG_INFO) {
			break;
		}
		if (pkt.type != COMPAT_M_CONFIG_INFO || pkt.size < 4) {
			continue;
		}
		text = (const char *)&pkt.body[3];
		if (strncasecmp(text, "ImagePath ", 10) == 0) {
			snprintf(s->image_path, sizeof(s->image_path), "%s",
				text + 10);
		} else if (strncasecmp(text, "Colorset ", 9) == 0) {
			unsigned int index;
			unsigned long fg;
			unsigned long bg;
			unsigned long hi;
			unsigned long sh;

			if (sscanf(text, "Colorset %x %lx %lx %lx %lx",
			    &index, &fg, &bg, &hi, &sh) == 5 &&
			    index < 256) {
				s->colorsets[index].defined = 1;
				s->colorsets[index].fg = fg;
				s->colorsets[index].bg = bg;
				s->colorsets[index].hilite = hi;
				s->colorsets[index].shadow = sh;
			}
		} else if (strncasecmp(text, "*FvwmScript: DefaultColorset", 28)
		    == 0) {
			s->default_colorset = atoi(text + 28);
		} else if (strncasecmp(text, "*FvwmScript: DefaultFont", 24) == 0) {
			const char *font = text + 24;

			while (*font == ' ' || *font == '"') {
				font++;
			}
			snprintf(s->default_font, sizeof(s->default_font), "%s",
				font);
		}
	}
	compat_send_window_list_request(s->to_fvwm);
	(void)script_path;
}

/* --- wayland setup ---------------------------------------------------- */

static int wayland_init(struct state *s)
{
	s->display = wl_display_connect(NULL);
	if (s->display == NULL) {
		log_msg("cannot connect to Wayland display");
		return -1;
	}
	s->registry = wl_display_get_registry(s->display);
	wl_registry_add_listener(s->registry, &registry_listener, s);
	if (wl_display_roundtrip(s->display) < 0) {
		return -1;
	}
	if (s->compositor == NULL || s->shm == NULL || s->wm_base == NULL) {
		log_msg("missing compositor/shm/xdg-shell globals");
		return -1;
	}

	s->surface = wl_compositor_create_surface(s->compositor);
	s->xdg_surface = xdg_wm_base_get_xdg_surface(s->wm_base, s->surface);
	xdg_surface_add_listener(s->xdg_surface, &xdg_surface_listener, s);
	s->toplevel = xdg_surface_get_toplevel(s->xdg_surface);
	xdg_toplevel_add_listener(s->toplevel, &toplevel_listener, s);
	xdg_toplevel_set_title(s->toplevel,
		s->script.title[0] != '\0' ? s->script.title : "FvwmScript");
	xdg_toplevel_set_app_id(s->toplevel, "FvwmScript");
	wl_surface_commit(s->surface);

	s->width = s->script.width;
	s->height = s->script.height;
	/* Wait for the first configure. */
	while (!s->configured && s->running) {
		if (wl_display_dispatch(s->display) < 0) {
			return -1;
		}
	}
	return 0;
}

/* --- main loop -------------------------------------------------------- */

int main(int argc, char **argv)
{
	struct state s;
	const char *script_arg;
	char script_path[4096];
	struct pollfd fds[2];

	memset(&s, 0, sizeof(s));
	s.running = 1;
	s.default_colorset = 22;
	s.default_font[0] = '\0';
	s.autotrigger_ms = -1;

	if (argc < 7) {
		log_msg("must be started by compatd "
			"(fds + 0 0 <script>)");
		return 1;
	}
	s.to_fvwm = atoi(argv[1]);
	s.from_fvwm = atoi(argv[2]);
	s.window_context = strtoul(argv[4], NULL, 16);
	script_arg = argv[6];

	if (strchr(script_arg, '/') != NULL) {
		snprintf(script_path, sizeof(script_path), "%s", script_arg);
	} else {
		const char *dir = getenv("FVWM_SCRIPTDIR");
		if (dir == NULL || *dir == '\0') {
			dir = "vendor/nscde/lib/scripts";
		}
		snprintf(script_path, sizeof(script_path), "%s/%s", dir,
			script_arg);
	}

	parse_script(script_path, &s.script);
	log_msg("script '%s': %dx%d, %d button(s), %d command(s)",
		s.script.title, s.script.width, s.script.height,
		s.script.nbuttons, s.script.ncommands);

	module_handshake(&s, script_path);

	if (wayland_init(&s) < 0) {
		return 1;
	}
	compat_send_finished_startup(s.to_fvwm);

	{
		const char *auto_click = getenv("NSCDE_POC_AUTOCLICK");
		if (auto_click != NULL && *auto_click != '\0') {
			s.autotrigger_ms = atoi(auto_click);
			if (s.autotrigger_ms <= 0) {
				s.autotrigger_ms = 800;
			}
		}
	}
	s.started_ms = now_ms();
	log_msg("window ready (%dx%d), entering event loop", s.width, s.height);
	commit_frame(&s);
	{
		const char *marker = getenv("NSCDE_POC_MARKER");
		if (marker != NULL) {
			log_msg("marker env=%s", marker);
		}
	}

	fds[0].fd = wl_display_get_fd(s.display);
	fds[0].events = POLLIN;
	fds[1].fd = s.from_fvwm;
	fds[1].events = POLLIN;

	while (s.running) {
		int timeout = 500;
		int rc;

		if (s.autotrigger_ms > 0) {
			long elapsed = now_ms() - s.started_ms;
			long remaining = s.autotrigger_ms - elapsed;
			if (remaining <= 0) {
				log_msg("autotrigger: sending command");
				s.script.pressed_button = 1;
				commit_frame(&s);
				send_command(&s);
				s.autotrigger_ms = -1;
			} else if (remaining < timeout) {
				timeout = (int)remaining;
			}
		}

		if (wl_display_flush(s.display) < 0 && errno != EAGAIN) {
			log_msg("display flush failed");
			break;
		}
		rc = poll(fds, 2, timeout);
		if (rc < 0) {
			if (errno == EINTR) {
				continue;
			}
			break;
		}
		if (fds[0].revents & POLLIN) {
			if (wl_display_dispatch(s.display) < 0) {
				break;
			}
		}
		if (fds[1].revents & (POLLIN | POLLHUP)) {
			struct compat_packet pkt;

			if (compat_read_packet(s.from_fvwm, &pkt) < 0) {
				log_msg("compatd pipe closed");
				break;
			}
			if (pkt.type == COMPAT_M_STRING && pkt.size > 3) {
				log_msg("message from compatd: %.120s",
					(const char *)&pkt.body[3]);
			} else if (pkt.type == COMPAT_M_CONFIG_INFO &&
			    pkt.size > 3) {
				const char *text =
					(const char *)&pkt.body[3];
				log_msg("config update: %.120s", text);
			} else if (pkt.type == COMPAT_M_NEW_DESK) {
				log_msg("desktop change packet");
			} else if (pkt.type != COMPAT_M_END_WINDOWLIST) {
				log_msg("packet type 0x%x", pkt.type);
			}
		}
	}

	if (s.pointer != NULL) {
		wl_pointer_destroy(s.pointer);
	}
	if (s.seat != NULL) {
		wl_seat_destroy(s.seat);
	}
	destroy_buffer(&s);
	if (s.toplevel != NULL) {
		xdg_toplevel_destroy(s.toplevel);
	}
	if (s.xdg_surface != NULL) {
		xdg_surface_destroy(s.xdg_surface);
	}
	if (s.surface != NULL) {
		wl_surface_destroy(s.surface);
	}
	if (s.wm_base != NULL) {
		xdg_wm_base_destroy(s.wm_base);
	}
	if (s.shm != NULL) {
		wl_shm_destroy(s.shm);
	}
	if (s.compositor != NULL) {
		wl_compositor_destroy(s.compositor);
	}
	if (s.registry != NULL) {
		wl_registry_destroy(s.registry);
	}
	wl_display_disconnect(s.display);
	return 0;
}
