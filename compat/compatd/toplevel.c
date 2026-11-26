/*
 * wlr-foreign-toplevel-management -> module window list (Phase 4).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L

#include "toplevel.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>

#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"

#define MAX_TOPLEVELS 64

struct toplevel_entry {
	struct zwlr_foreign_toplevel_handle_v1 *handle;
	char title[256];
	char app_id[256];
	unsigned int state;
};

struct toplevel_bridge {
	struct wl_display *display;
	struct wl_registry *registry;
	struct zwlr_foreign_toplevel_manager_v1 *manager;
	struct toplevel_entry entries[MAX_TOPLEVELS];
	int count;
	int changed;
	char last_summary[2048];
	void (*on_change)(void *data, int count, const char *summary);
	void *data;
};

static void log_msg(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "compatd: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static void build_summary(struct toplevel_bridge *b, char *out, size_t outsz,
	int *count)
{
	size_t used;
	int i;
	int live = 0;

	for (i = 0; i < b->count; i++) {
		if (b->entries[i].handle != NULL) {
			live++;
		}
	}
	*count = live;
	used = (size_t)snprintf(out, outsz, "%d", live);
	for (i = 0; i < b->count && used + 2 < outsz; i++) {
		char title[256];
		char *p;

		if (b->entries[i].handle == NULL) {
			continue;
		}
		snprintf(title, sizeof(title), "%s", b->entries[i].title);
		for (p = title; *p != '\0'; p++) {
			if (*p == '|') {
				*p = ' ';
			}
		}
		used += (size_t)snprintf(out + used, outsz - used, "|%s",
			title);
	}
	if (count != NULL) {
		*count = live;
	}
}

static void emit(struct toplevel_bridge *b)
{
	char summary[2048];
	int count;

	if (!b->changed) {
		return;
	}
	b->changed = 0;
	build_summary(b, summary, sizeof(summary), &count);
	if (strcmp(summary, b->last_summary) == 0) {
		return;
	}
	snprintf(b->last_summary, sizeof(b->last_summary), "%s", summary);
	if (b->on_change != NULL) {
		b->on_change(b->data, count, summary);
	}
}

static struct toplevel_entry *entry_for(struct toplevel_bridge *b,
	struct zwlr_foreign_toplevel_handle_v1 *handle)
{
	int i;

	for (i = 0; i < b->count; i++) {
		if (b->entries[i].handle == handle) {
			return &b->entries[i];
		}
	}
	if (b->count >= MAX_TOPLEVELS) {
		return NULL;
	}
	memset(&b->entries[b->count], 0, sizeof(b->entries[0]));
	b->entries[b->count].handle = handle;
	return &b->entries[b->count++];
}

static void remove_entry(struct toplevel_bridge *b,
	struct zwlr_foreign_toplevel_handle_v1 *handle)
{
	int i;

	for (i = 0; i < b->count; i++) {
		if (b->entries[i].handle == handle) {
			int j;

			for (j = i; j < b->count - 1; j++) {
				b->entries[j] = b->entries[j + 1];
			}
			b->count--;
			return;
		}
	}
}

static void on_toplevel_title(void *data,
	struct zwlr_foreign_toplevel_handle_v1 *handle, const char *title)
{
	struct toplevel_bridge *b = data;
	struct toplevel_entry *e = entry_for(b, handle);

	if (e != NULL) {
		snprintf(e->title, sizeof(e->title), "%s",
			title != NULL ? title : "");
		b->changed = 1;
	}
}

static void on_toplevel_app_id(void *data,
	struct zwlr_foreign_toplevel_handle_v1 *handle, const char *app_id)
{
	struct toplevel_bridge *b = data;
	struct toplevel_entry *e = entry_for(b, handle);

	if (e != NULL) {
		snprintf(e->app_id, sizeof(e->app_id), "%s",
			app_id != NULL ? app_id : "");
		b->changed = 1;
	}
}

static void on_toplevel_output_enter(void *data,
	struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output)
{
	(void)data;
	(void)handle;
	(void)output;
}

static void on_toplevel_output_leave(void *data,
	struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output)
{
	(void)data;
	(void)handle;
	(void)output;
}

static void on_toplevel_state(void *data,
	struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_array *state)
{
	struct toplevel_bridge *b = data;
	struct toplevel_entry *e = entry_for(b, handle);

	(void)state;
	if (e != NULL) {
		b->changed = 1;
	}
}

static void on_toplevel_done(void *data,
	struct zwlr_foreign_toplevel_handle_v1 *handle)
{
	struct toplevel_bridge *b = data;

	(void)handle;
	emit(b);
}

static void on_toplevel_closed(void *data,
	struct zwlr_foreign_toplevel_handle_v1 *handle)
{
	struct toplevel_bridge *b = data;

	remove_entry(b, handle);
	zwlr_foreign_toplevel_handle_v1_destroy(handle);
	b->changed = 1;
	emit(b);
}

static const struct zwlr_foreign_toplevel_handle_v1_listener
	toplevel_listener = {
	.title = on_toplevel_title,
	.app_id = on_toplevel_app_id,
	.output_enter = on_toplevel_output_enter,
	.output_leave = on_toplevel_output_leave,
	.state = on_toplevel_state,
	.done = on_toplevel_done,
	.closed = on_toplevel_closed,
};

static void on_manager_toplevel(void *data,
	struct zwlr_foreign_toplevel_manager_v1 *manager,
	struct zwlr_foreign_toplevel_handle_v1 *handle)
{
	struct toplevel_bridge *b = data;

	(void)manager;
	entry_for(b, handle);
	zwlr_foreign_toplevel_handle_v1_add_listener(handle,
		&toplevel_listener, b);
	b->changed = 1;
}

static void on_manager_finished(void *data,
	struct zwlr_foreign_toplevel_manager_v1 *manager)
{
	struct toplevel_bridge *b = data;

	(void)manager;
	b->manager = NULL;
}

static const struct zwlr_foreign_toplevel_manager_v1_listener
	manager_listener = {
	.toplevel = on_manager_toplevel,
	.finished = on_manager_finished,
};

static void registry_global(void *data, struct wl_registry *registry,
	uint32_t name, const char *interface, uint32_t version)
{
	struct toplevel_bridge *b = data;

	if (strcmp(interface,
	    zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
		b->manager = wl_registry_bind(registry, name,
			&zwlr_foreign_toplevel_manager_v1_interface,
			version >= 3 ? 3 : version);
		zwlr_foreign_toplevel_manager_v1_add_listener(b->manager,
			&manager_listener, b);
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

int toplevel_bridge_init(struct toplevel_bridge **out,
	void (*on_change)(void *data, int count, const char *summary),
	void *data)
{
	struct toplevel_bridge *b;

	if (out == NULL) {
		return -1;
	}
	*out = NULL;
	b = calloc(1, sizeof(*b));
	if (b == NULL) {
		return -1;
	}
	b->display = wl_display_connect(NULL);
	if (b->display == NULL) {
		log_msg("toplevel: cannot connect to Wayland display");
		free(b);
		return -1;
	}
	b->on_change = on_change;
	b->data = data;
	b->registry = wl_display_get_registry(b->display);
	wl_registry_add_listener(b->registry, &registry_listener, b);
	if (wl_display_roundtrip(b->display) < 0 || b->manager == NULL) {
		log_msg("toplevel: zwlr_foreign_toplevel_manager_v1 "
			"not available");
		toplevel_bridge_destroy(b);
		return -1;
	}
	if (wl_display_roundtrip(b->display) < 0) {
		toplevel_bridge_destroy(b);
		return -1;
	}
	emit(b);
	*out = b;
	return 0;
}

int toplevel_bridge_fd(struct toplevel_bridge *bridge)
{
	return bridge != NULL && bridge->display != NULL ?
		wl_display_get_fd(bridge->display) : -1;
}

int toplevel_bridge_dispatch(struct toplevel_bridge *bridge)
{
	if (bridge == NULL || bridge->display == NULL) {
		return -1;
	}
	return wl_display_dispatch(bridge->display) < 0 ? -1 : 0;
}

int toplevel_bridge_flush(struct toplevel_bridge *bridge)
{
	if (bridge == NULL || bridge->display == NULL) {
		return -1;
	}
	return wl_display_flush(bridge->display) < 0 && errno != EAGAIN ?
		-1 : 0;
}

void toplevel_bridge_snapshot(struct toplevel_bridge *bridge, char *out,
	size_t outsz, int *count)
{
	if (bridge == NULL) {
		if (out != NULL && outsz > 0) {
			out[0] = '\0';
		}
		if (count != NULL) {
			*count = 0;
		}
		return;
	}
	build_summary(bridge, out, outsz, count);
}

void toplevel_bridge_destroy(struct toplevel_bridge *bridge)
{
	int i;

	if (bridge == NULL) {
		return;
	}
	for (i = 0; i < bridge->count; i++) {
		if (bridge->entries[i].handle != NULL) {
			zwlr_foreign_toplevel_handle_v1_destroy(
				bridge->entries[i].handle);
		}
	}
	if (bridge->manager != NULL) {
		zwlr_foreign_toplevel_manager_v1_destroy(bridge->manager);
	}
	if (bridge->registry != NULL) {
		wl_registry_destroy(bridge->registry);
	}
	if (bridge->display != NULL) {
		wl_display_flush(bridge->display);
		wl_display_disconnect(bridge->display);
	}
	free(bridge);
}
