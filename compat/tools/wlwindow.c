/*
 * wlwindow — minimal xdg-shell test window for the compat layer.
 *
 * Used by compat/test/p4-3-toplevel.sh to exercise the foreign-toplevel
 * bridge: creates a titled toplevel and exits after --run-ms.
 *
 * Usage: wlwindow [--title T] [--run-ms M] [--width W] [--height H]
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <linux/memfd.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "xdg-shell-client-protocol.h"

struct wlwindow {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct wl_buffer *buffer;
	void *pixels;
	int width;
	int height;
	int configured;
	int running;
};

static long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int create_shm_file(size_t size)
{
	int fd = memfd_create("wlwindow", MFD_CLOEXEC);

	if (fd < 0) {
		return -1;
	}
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static struct wl_buffer *make_buffer(struct wlwindow *w)
{
	int stride = w->width * 4;
	size_t size = (size_t)stride * w->height;
	int fd = create_shm_file(size);
	struct wl_shm_pool *pool;
	struct wl_buffer *buffer;
	unsigned int *pixels;
	int i;

	if (fd < 0) {
		return NULL;
	}
	w->pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
		0);
	if (w->pixels == MAP_FAILED) {
		w->pixels = NULL;
		close(fd);
		return NULL;
	}
	pixels = w->pixels;
	for (i = 0; i < w->width * w->height; i++) {
		pixels[i] = 0xff336699;
	}
	pool = wl_shm_create_pool(w->shm, fd, (int32_t)size);
	buffer = wl_shm_pool_create_buffer(pool, 0, w->width, w->height,
		stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return buffer;
}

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
	struct wlwindow *w = data;

	xdg_surface_ack_configure(surface, serial);
	if (!w->configured) {
		w->buffer = make_buffer(w);
		w->configured = 1;
	}
	if (w->buffer != NULL) {
		wl_surface_attach(w->surface, w->buffer, 0, 0);
		wl_surface_damage_buffer(w->surface, 0, 0, w->width, w->height);
	}
	wl_surface_commit(w->surface);
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = xdg_surface_configure,
};

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel,
	int32_t width, int32_t height, struct wl_array *states)
{
	struct wlwindow *w = data;

	(void)toplevel;
	(void)states;
	if (width > 0) {
		w->width = width;
	}
	if (height > 0) {
		w->height = height;
	}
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
	struct wlwindow *w = data;

	(void)toplevel;
	w->running = 0;
}

static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = toplevel_configure,
	.close = toplevel_close,
	.configure_bounds = toplevel_configure_bounds,
	.wm_capabilities = toplevel_wm_capabilities,
};

static void registry_global(void *data, struct wl_registry *registry,
	uint32_t name, const char *interface, uint32_t version)
{
	struct wlwindow *w = data;

	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		w->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		w->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		w->wm_base = wl_registry_bind(registry, name,
			&xdg_wm_base_interface, version >= 4 ? 4 : version);
		xdg_wm_base_add_listener(w->wm_base, &wm_base_listener, w);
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

int main(int argc, char **argv)
{
	struct wlwindow w;
	const char *title = "P4 Test Window";
	int run_ms = 1500;
	struct pollfd pfd;
	long started;
	int i;

	memset(&w, 0, sizeof(w));
	w.width = 200;
	w.height = 120;
	w.running = 1;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) {
			title = argv[++i];
		} else if (strcmp(argv[i], "--run-ms") == 0 && i + 1 < argc) {
			run_ms = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
			w.width = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
			w.height = atoi(argv[++i]);
		}
	}

	w.display = wl_display_connect(NULL);
	if (w.display == NULL) {
		fprintf(stderr, "wlwindow: cannot connect to Wayland\n");
		return 1;
	}
	w.registry = wl_display_get_registry(w.display);
	wl_registry_add_listener(w.registry, &registry_listener, &w);
	if (wl_display_roundtrip(w.display) < 0 || w.compositor == NULL ||
	    w.shm == NULL || w.wm_base == NULL) {
		fprintf(stderr, "wlwindow: missing compositor/shm/xdg-shell\n");
		return 1;
	}
	w.surface = wl_compositor_create_surface(w.compositor);
	w.xdg_surface = xdg_wm_base_get_xdg_surface(w.wm_base, w.surface);
	xdg_surface_add_listener(w.xdg_surface, &xdg_surface_listener, &w);
	w.toplevel = xdg_surface_get_toplevel(w.xdg_surface);
	xdg_toplevel_add_listener(w.toplevel, &toplevel_listener, &w);
	xdg_toplevel_set_title(w.toplevel, title);
	xdg_toplevel_set_app_id(w.toplevel, "nscde-wlwindow");
	wl_surface_commit(w.surface);

	started = now_ms();
	pfd.fd = wl_display_get_fd(w.display);
	pfd.events = POLLIN;
	while (w.running) {
		int timeout = 200;
		long elapsed = now_ms() - started;

		if (elapsed >= run_ms) {
			break;
		}
		if (run_ms - elapsed < timeout) {
			timeout = (int)(run_ms - elapsed);
		}
		wl_display_flush(w.display);
		if (poll(&pfd, 1, timeout) > 0 &&
		    (pfd.revents & POLLIN)) {
			if (wl_display_dispatch(w.display) < 0) {
				break;
			}
		}
	}

	if (w.toplevel != NULL) {
		xdg_toplevel_destroy(w.toplevel);
	}
	if (w.xdg_surface != NULL) {
		xdg_surface_destroy(w.xdg_surface);
	}
	if (w.surface != NULL) {
		wl_surface_destroy(w.surface);
	}
	if (w.buffer != NULL) {
		wl_buffer_destroy(w.buffer);
	}
	wl_display_flush(w.display);
	wl_display_disconnect(w.display);
	return 0;
}
