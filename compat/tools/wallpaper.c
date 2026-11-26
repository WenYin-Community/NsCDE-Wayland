/*
 * nscde-wallpaper — per-desk wallpaper for labwc (Phase 4).
 *
 * A background-layer client (wlr-layer-shell) that listens to
 * ext-workspace-v1 and switches the image when the active workspace
 * changes. Images are given per desk with --map N:PATH or a directory
 * convention (--dir DIR: deskN.png).
 *
 * Usage:
 *   nscde-wallpaper --dir DIR [--run-ms M]
 *   nscde-wallpaper --map 0:red.png --map 2:blue.png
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
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "ext-workspace-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#define MAX_MAPS 16
#define MAX_WORKSPACES 32
#define MAX_IMAGE_PATH 4096

struct wall_map {
	int desk;
	char path[MAX_IMAGE_PATH];
};

struct ws_entry {
	struct ext_workspace_handle_v1 *handle;
	unsigned int state;
};

struct wallpaper {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;

	struct ext_workspace_manager_v1 *manager;
	struct ws_entry workspaces[MAX_WORKSPACES];
	int nworkspaces;
	int ws_ready;
	int ws_changed;
	int current_desk;
	int desk_from_workspace;

	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct wl_buffer *buffer;
	void *pixels;
	size_t pixels_size;
	int width;
	int height;
	int configured;

	struct wall_map maps[MAX_MAPS];
	int nmaps;
	char dir[MAX_IMAGE_PATH];
	char loaded_path[MAX_IMAGE_PATH];

	int running;
	int run_ms;
};

static void log_msg(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "nscde-wallpaper: ");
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

/* --- workspace listener ----------------------------------------------- */

static struct ws_entry *entry_for(struct wallpaper *w,
	struct ext_workspace_handle_v1 *handle)
{
	int i;

	for (i = 0; i < w->nworkspaces; i++) {
		if (w->workspaces[i].handle == handle) {
			return &w->workspaces[i];
		}
	}
	if (w->nworkspaces >= MAX_WORKSPACES) {
		return NULL;
	}
	memset(&w->workspaces[w->nworkspaces], 0, sizeof(w->workspaces[0]));
	w->workspaces[w->nworkspaces].handle = handle;
	return &w->workspaces[w->nworkspaces++];
}

static void ws_state(void *data, struct ext_workspace_handle_v1 *handle,
	uint32_t state)
{
	struct wallpaper *w = data;
	struct ws_entry *e = entry_for(w, handle);

	if (e != NULL) {
		e->state = state;
		w->ws_changed = 1;
	}
}

static void ws_name(void *data, struct ext_workspace_handle_v1 *handle,
	const char *name)
{
	(void)data;
	(void)handle;
	(void)name;
}

static void ws_id(void *data, struct ext_workspace_handle_v1 *handle,
	const char *id)
{
	(void)data;
	(void)handle;
	(void)id;
}

static void ws_coordinates(void *data,
	struct ext_workspace_handle_v1 *handle, struct wl_array *coordinates)
{
	(void)data;
	(void)handle;
	(void)coordinates;
}

static void ws_caps(void *data, struct ext_workspace_handle_v1 *handle,
	uint32_t caps)
{
	(void)data;
	(void)handle;
	(void)caps;
}

static void ws_removed(void *data, struct ext_workspace_handle_v1 *handle)
{
	struct wallpaper *w = data;
	struct ws_entry *e = entry_for(w, handle);

	if (e != NULL) {
		e->handle = NULL;
	}
	ext_workspace_handle_v1_destroy(handle);
}

static const struct ext_workspace_handle_v1_listener ws_listener = {
	.id = ws_id,
	.name = ws_name,
	.coordinates = ws_coordinates,
	.state = ws_state,
	.capabilities = ws_caps,
	.removed = ws_removed,
};

static void ws_group_enter(void *data,
	struct ext_workspace_group_handle_v1 *group,
	struct ext_workspace_handle_v1 *handle)
{
	(void)data;
	(void)group;
	(void)handle;
}

static void ws_group_caps(void *data,
	struct ext_workspace_group_handle_v1 *group, uint32_t caps)
{
	(void)data;
	(void)group;
	(void)caps;
}

static void ws_group_output_enter(void *data,
	struct ext_workspace_group_handle_v1 *group, struct wl_output *output)
{
	(void)data;
	(void)group;
	(void)output;
}

static void ws_group_output_leave(void *data,
	struct ext_workspace_group_handle_v1 *group, struct wl_output *output)
{
	(void)data;
	(void)group;
	(void)output;
}

static void ws_group_leave(void *data,
	struct ext_workspace_group_handle_v1 *group,
	struct ext_workspace_handle_v1 *handle)
{
	(void)data;
	(void)group;
	(void)handle;
}

static void ws_group_removed(void *data,
	struct ext_workspace_group_handle_v1 *group)
{
	(void)data;
	ext_workspace_group_handle_v1_destroy(group);
}

static const struct ext_workspace_group_handle_v1_listener group_listener = {
	.capabilities = ws_group_caps,
	.output_enter = ws_group_output_enter,
	.output_leave = ws_group_output_leave,
	.workspace_enter = ws_group_enter,
	.workspace_leave = ws_group_leave,
	.removed = ws_group_removed,
};

static void ws_group(void *data, struct ext_workspace_manager_v1 *manager,
	struct ext_workspace_group_handle_v1 *group)
{
	(void)data;
	(void)manager;
	ext_workspace_group_handle_v1_add_listener(group, &group_listener,
		data);
}

static void ws_workspace(void *data, struct ext_workspace_manager_v1 *manager,
	struct ext_workspace_handle_v1 *handle)
{
	struct wallpaper *w = data;

	(void)manager;
	entry_for(w, handle);
	ext_workspace_handle_v1_add_listener(handle, &ws_listener, w);
	w->ws_changed = 1;
}

static void ws_done(void *data, struct ext_workspace_manager_v1 *manager)
{
	struct wallpaper *w = data;
	int live = 0;
	int active = -1;
	int i;

	(void)manager;
	w->ws_ready = 1;
	for (i = 0; i < w->nworkspaces; i++) {
		if (w->workspaces[i].handle == NULL) {
			continue;
		}
		if (w->workspaces[i].state &
		    EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) {
			active = live;
		}
		live++;
	}
	if (active < 0) {
		return;
	}
	if (!w->desk_from_workspace || active != w->current_desk) {
		w->desk_from_workspace = 1;
		w->current_desk = active;
		w->ws_changed = 1;
	}
}

static void ws_finished(void *data,
	struct ext_workspace_manager_v1 *manager)
{
	struct wallpaper *w = data;

	(void)manager;
	w->manager = NULL;
}

static const struct ext_workspace_manager_v1_listener manager_listener = {
	.workspace_group = ws_group,
	.workspace = ws_workspace,
	.done = ws_done,
	.finished = ws_finished,
};

/* --- drawing ---------------------------------------------------------- */

static int image_for_desk(struct wallpaper *w, char *out, size_t outsz)
{
	int i;
	char candidate[MAX_IMAGE_PATH];

	for (i = 0; i < w->nmaps; i++) {
		if (w->maps[i].desk == w->current_desk) {
			snprintf(out, outsz, "%s", w->maps[i].path);
			return 0;
		}
	}
	if (w->dir[0] != '\0') {
		snprintf(candidate, sizeof(candidate), "%s/desk%d.png",
			w->dir, w->current_desk);
		if (access(candidate, R_OK) == 0) {
			snprintf(out, outsz, "%s", candidate);
			return 0;
		}
	}
	return -1;
}

static void draw(struct wallpaper *w)
{
	cairo_surface_t *image;
	cairo_surface_t *target;
	cairo_t *cr;
	char path[MAX_IMAGE_PATH];

	if (!w->configured || w->pixels == NULL) {
		return;
	}
	target = cairo_image_surface_create_for_data(w->pixels,
		CAIRO_FORMAT_ARGB32, w->width, w->height, w->width * 4);
	cr = cairo_create(target);
	if (image_for_desk(w, path, sizeof(path)) != 0) {
		log_msg("desk %d: no image", w->current_desk);
		cairo_set_source_rgb(cr, 0.28, 0.30, 0.34);
		cairo_rectangle(cr, 0, 0, w->width, w->height);
		cairo_fill(cr);
	} else {
		image = cairo_image_surface_create_from_png(path);
		if (cairo_surface_status(image) != CAIRO_STATUS_SUCCESS) {
			log_msg("cannot load %s", path);
			cairo_surface_destroy(image);
			cairo_set_source_rgb(cr, 0.28, 0.30, 0.34);
			cairo_rectangle(cr, 0, 0, w->width, w->height);
			cairo_fill(cr);
		} else {
			int iw = cairo_image_surface_get_width(image);
			int ih = cairo_image_surface_get_height(image);
			double scale = 1.0;

			if (iw > 0 && ih > 0) {
				double sx = (double)w->width / iw;
				double sy = (double)w->height / ih;

				scale = sx > sy ? sx : sy;
			}
			cairo_save(cr);
			cairo_scale(cr, scale, scale);
			cairo_set_source_surface(cr,
				image,
				(w->width / scale - iw) / 2.0,
				(w->height / scale - ih) / 2.0);
			cairo_paint(cr);
			cairo_restore(cr);
			cairo_surface_destroy(image);
			if (strcmp(w->loaded_path, path) != 0) {
				snprintf(w->loaded_path,
					sizeof(w->loaded_path), "%s", path);
				log_msg("desk %d -> %s", w->current_desk,
					path);
			}
		}
	}
	cairo_destroy(cr);
	cairo_surface_flush(target);
	cairo_surface_destroy(target);
}

/* --- wayland plumbing ------------------------------------------------- */

static int create_shm_file(size_t size)
{
	int fd = memfd_create("nscde-wallpaper", MFD_CLOEXEC);

	if (fd < 0) {
		return -1;
	}
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int make_buffer(struct wallpaper *w)
{
	int stride = w->width * 4;
	size_t size = (size_t)stride * w->height;
	int fd = create_shm_file(size);
	struct wl_shm_pool *pool;

	if (fd < 0) {
		return -1;
	}
	w->pixels = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
		0);
	if (w->pixels == MAP_FAILED) {
		w->pixels = NULL;
		close(fd);
		return -1;
	}
	w->pixels_size = size;
	pool = wl_shm_create_pool(w->shm, fd, (int32_t)size);
	w->buffer = wl_shm_pool_create_buffer(pool, 0, w->width, w->height,
		stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return w->buffer != NULL ? 0 : -1;
}

static void commit(struct wallpaper *w)
{
	if (w->buffer == NULL || w->surface == NULL) {
		return;
	}
	draw(w);
	wl_surface_attach(w->surface, w->buffer, 0, 0);
	wl_surface_damage_buffer(w->surface, 0, 0, w->width, w->height);
	wl_surface_commit(w->surface);
}

static void layer_configure(void *data,
	struct zwlr_layer_surface_v1 *surface, uint32_t serial,
	uint32_t width, uint32_t height)
{
	struct wallpaper *w = data;

	zwlr_layer_surface_v1_ack_configure(surface, serial);
	if (width > 0) {
		w->width = (int)width;
	}
	if (height > 0) {
		w->height = (int)height;
	}
	if (!w->configured) {
		w->configured = 1;
		if (make_buffer(w) != 0) {
			log_msg("cannot allocate buffer");
			return;
		}
		log_msg("configured %dx%d", w->width, w->height);
	}
	commit(w);
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *surface)
{
	struct wallpaper *w = data;

	(void)surface;
	w->running = 0;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
	.configure = layer_configure,
	.closed = layer_closed,
};

static void registry_global(void *data, struct wl_registry *registry,
	uint32_t name, const char *interface, uint32_t version)
{
	struct wallpaper *w = data;

	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		w->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		w->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface,
	    zwlr_layer_shell_v1_interface.name) == 0) {
		w->layer_shell = wl_registry_bind(registry, name,
			&zwlr_layer_shell_v1_interface,
			version >= 4 ? 4 : version);
	} else if (strcmp(interface,
	    ext_workspace_manager_v1_interface.name) == 0) {
		w->manager = wl_registry_bind(registry, name,
			&ext_workspace_manager_v1_interface, 1);
		ext_workspace_manager_v1_add_listener(w->manager,
			&manager_listener, w);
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
	struct wallpaper w;
	struct pollfd pfd;
	long started;
	int waited;
	int i;

	memset(&w, 0, sizeof(w));
	w.running = 1;
	w.run_ms = -1;
	w.current_desk = 0;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--map") == 0 && i + 1 < argc) {
			char *arg = argv[++i];
			char *colon = strchr(arg, ':');

			if (colon == NULL || w.nmaps >= MAX_MAPS) {
				continue;
			}
			w.maps[w.nmaps].desk = atoi(arg);
			snprintf(w.maps[w.nmaps].path,
				sizeof(w.maps[w.nmaps].path), "%s", colon + 1);
			w.nmaps++;
		} else if (strcmp(argv[i], "--dir") == 0 && i + 1 < argc) {
			snprintf(w.dir, sizeof(w.dir), "%s", argv[++i]);
		} else if (strcmp(argv[i], "--run-ms") == 0 && i + 1 < argc) {
			w.run_ms = atoi(argv[++i]);
		}
	}

	w.display = wl_display_connect(NULL);
	if (w.display == NULL) {
		log_msg("cannot connect to Wayland display");
		return 1;
	}
	w.registry = wl_display_get_registry(w.display);
	wl_registry_add_listener(w.registry, &registry_listener, &w);
	if (wl_display_roundtrip(w.display) < 0 || w.compositor == NULL ||
	    w.shm == NULL || w.layer_shell == NULL) {
		log_msg("missing compositor/shm/layer-shell");
		return 1;
	}
	if (w.manager != NULL && wl_display_roundtrip(w.display) < 0) {
		return 1;
	}
	/* Wait briefly for the initial workspace state. */
	pfd.fd = wl_display_get_fd(w.display);
	pfd.events = POLLIN;
	waited = 0;
	while (w.manager != NULL && !w.ws_ready && waited < 1000) {
		if (wl_display_flush(w.display) < 0 && errno != EAGAIN) {
			break;
		}
		if (poll(&pfd, 1, 100) > 0 && (pfd.revents & POLLIN)) {
			if (wl_display_dispatch(w.display) < 0) {
				return 1;
			}
		}
		waited += 100;
	}

	w.surface = wl_compositor_create_surface(w.compositor);
	w.layer_surface = zwlr_layer_shell_v1_get_layer_surface(w.layer_shell,
		w.surface, NULL, ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
		"nscde-wallpaper");
	zwlr_layer_surface_v1_add_listener(w.layer_surface, &layer_listener,
		&w);
	zwlr_layer_surface_v1_set_size(w.layer_surface, 0, 0);
	zwlr_layer_surface_v1_set_anchor(w.layer_surface,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(w.layer_surface, -1);
	wl_surface_commit(w.surface);

	started = now_ms();
	while (w.running) {
		int timeout = 200;
		long elapsed = now_ms() - started;

		if (w.run_ms >= 0 && elapsed >= w.run_ms) {
			break;
		}
		if (w.run_ms >= 0 && w.run_ms - elapsed < timeout) {
			timeout = (int)(w.run_ms - elapsed);
		}
		wl_display_flush(w.display);
		if (poll(&pfd, 1, timeout) > 0 && (pfd.revents & POLLIN)) {
			if (wl_display_dispatch(w.display) < 0) {
				break;
			}
		}
		if (w.ws_changed && w.configured) {
			w.ws_changed = 0;
			commit(&w);
		}
	}

	if (w.layer_surface != NULL) {
		zwlr_layer_surface_v1_destroy(w.layer_surface);
	}
	wl_display_disconnect(w.display);
	return 0;
}
