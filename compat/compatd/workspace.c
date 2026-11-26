/*
 * ext-workspace-v1 -> fvwm desk bridge (Phase 4).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L

#include "workspace.h"

#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>

#include "ext-workspace-v1-client-protocol.h"

#define MAX_WORKSPACES 64

struct ws_entry {
	struct ext_workspace_handle_v1 *handle;
	char *name;
	unsigned int state;
	int removed;
};

struct workspace_bridge {
	struct wl_display *display;
	struct wl_registry *registry;
	struct ext_workspace_manager_v1 *manager;
	struct ws_entry entries[MAX_WORKSPACES];
	int count;
	int active;      /* 0-based index among live workspaces, -1 unknown */
	int ready;
	int signaled;
	int changed;
	void (*on_change)(void *data, int desk, int count);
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

static struct ws_entry *entry_for(struct workspace_bridge *b,
	struct ext_workspace_handle_v1 *handle)
{
	int i;

	for (i = 0; i < b->count; i++) {
		if (b->entries[i].handle == handle) {
			return &b->entries[i];
		}
	}
	if (b->count >= MAX_WORKSPACES) {
		return NULL;
	}
	memset(&b->entries[b->count], 0, sizeof(b->entries[0]));
	b->entries[b->count].handle = handle;
	return &b->entries[b->count++];
}

static void workspace_emit(struct workspace_bridge *b)
{
	int live = 0;
	int active = -1;
	int i;

	if (!b->ready) {
		return;
	}
	for (i = 0; i < b->count; i++) {
		if (b->entries[i].removed) {
			continue;
		}
		if (b->entries[i].state &
		    EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) {
			active = live;
		}
		live++;
	}
	if (active < 0) {
		active = 0;
	}
	if (!b->signaled || b->changed || active != b->active) {
		b->active = active;
		b->changed = 0;
		b->signaled = 1;
		if (b->on_change != NULL) {
			b->on_change(b->data, active, live);
		}
	}
}

static void on_workspace_id(void *data,
	struct ext_workspace_handle_v1 *handle, const char *id)
{
	(void)data;
	(void)handle;
	(void)id;
}

static void on_workspace_name(void *data,
	struct ext_workspace_handle_v1 *handle, const char *name)
{
	struct workspace_bridge *b = data;
	struct ws_entry *e = entry_for(b, handle);

	if (e != NULL) {
		free(e->name);
		e->name = name != NULL ? strdup(name) : NULL;
	}
}

static void on_workspace_coordinates(void *data,
	struct ext_workspace_handle_v1 *handle, struct wl_array *coordinates)
{
	(void)data;
	(void)handle;
	(void)coordinates;
}

static void on_workspace_state(void *data,
	struct ext_workspace_handle_v1 *handle, uint32_t state)
{
	struct workspace_bridge *b = data;
	struct ws_entry *e = entry_for(b, handle);

	if (e != NULL) {
		e->state = state;
		b->changed = 1;
	}
}

static void on_workspace_caps(void *data,
	struct ext_workspace_handle_v1 *handle, uint32_t caps)
{
	(void)data;
	(void)handle;
	(void)caps;
}

static void on_workspace_removed(void *data,
	struct ext_workspace_handle_v1 *handle)
{
	struct workspace_bridge *b = data;
	struct ws_entry *e = entry_for(b, handle);

	if (e != NULL) {
		e->removed = 1;
		e->handle = NULL;
		b->changed = 1;
	}
	ext_workspace_handle_v1_destroy(handle);
}

static const struct ext_workspace_handle_v1_listener workspace_listener = {
	.id = on_workspace_id,
	.name = on_workspace_name,
	.coordinates = on_workspace_coordinates,
	.state = on_workspace_state,
	.capabilities = on_workspace_caps,
	.removed = on_workspace_removed,
};

static void on_group_caps(void *data,
	struct ext_workspace_group_handle_v1 *group, uint32_t caps)
{
	(void)data;
	(void)group;
	(void)caps;
}

static void on_group_output_enter(void *data,
	struct ext_workspace_group_handle_v1 *group, struct wl_output *output)
{
	(void)data;
	(void)group;
	(void)output;
}

static void on_group_output_leave(void *data,
	struct ext_workspace_group_handle_v1 *group, struct wl_output *output)
{
	(void)data;
	(void)group;
	(void)output;
}

static void on_group_workspace_enter(void *data,
	struct ext_workspace_group_handle_v1 *group,
	struct ext_workspace_handle_v1 *handle)
{
	struct workspace_bridge *b = data;

	(void)group;
	entry_for(b, handle);
}

static void on_group_workspace_leave(void *data,
	struct ext_workspace_group_handle_v1 *group,
	struct ext_workspace_handle_v1 *handle)
{
	(void)data;
	(void)group;
	(void)handle;
}

static void on_group_removed(void *data,
	struct ext_workspace_group_handle_v1 *group)
{
	(void)data;
	ext_workspace_group_handle_v1_destroy(group);
}

static const struct ext_workspace_group_handle_v1_listener group_listener = {
	.capabilities = on_group_caps,
	.output_enter = on_group_output_enter,
	.output_leave = on_group_output_leave,
	.workspace_enter = on_group_workspace_enter,
	.workspace_leave = on_group_workspace_leave,
	.removed = on_group_removed,
};

static void on_manager_workspace_group(void *data,
	struct ext_workspace_manager_v1 *manager,
	struct ext_workspace_group_handle_v1 *group)
{
	(void)data;
	(void)manager;
	ext_workspace_group_handle_v1_add_listener(group, &group_listener,
		data);
}

static void on_manager_workspace(void *data,
	struct ext_workspace_manager_v1 *manager,
	struct ext_workspace_handle_v1 *handle)
{
	struct workspace_bridge *b = data;

	(void)manager;
	entry_for(b, handle);
	ext_workspace_handle_v1_add_listener(handle, &workspace_listener, b);
}

static void on_manager_done(void *data,
	struct ext_workspace_manager_v1 *manager)
{
	struct workspace_bridge *b = data;

	(void)manager;
	b->ready = 1;
	workspace_emit(b);
}

static void on_manager_finished(void *data,
	struct ext_workspace_manager_v1 *manager)
{
	struct workspace_bridge *b = data;

	(void)manager;
	b->manager = NULL;
}

static const struct ext_workspace_manager_v1_listener manager_listener = {
	.workspace_group = on_manager_workspace_group,
	.workspace = on_manager_workspace,
	.done = on_manager_done,
	.finished = on_manager_finished,
};

static void registry_global(void *data, struct wl_registry *registry,
	uint32_t name, const char *interface, uint32_t version)
{
	struct workspace_bridge *b = data;

	if (strcmp(interface,
	    ext_workspace_manager_v1_interface.name) == 0) {
		b->manager = wl_registry_bind(registry, name,
			&ext_workspace_manager_v1_interface,
			version >= 1 ? 1 : version);
		ext_workspace_manager_v1_add_listener(b->manager,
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

int workspace_bridge_init(struct workspace_bridge **out,
	void (*on_change)(void *data, int desk, int count), void *data)
{
	struct workspace_bridge *b;
	struct pollfd pfd;
	int waited = 0;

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
		log_msg("workspace: cannot connect to Wayland display");
		free(b);
		return -1;
	}
	b->on_change = on_change;
	b->data = data;
	b->active = -1;
	b->registry = wl_display_get_registry(b->display);
	wl_registry_add_listener(b->registry, &registry_listener, b);
	if (wl_display_roundtrip(b->display) < 0 || b->manager == NULL) {
		log_msg("workspace: ext_workspace_manager_v1 not available");
		workspace_bridge_destroy(b);
		return -1;
	}
	if (wl_display_roundtrip(b->display) < 0) {
		workspace_bridge_destroy(b);
		return -1;
	}
	/* Wait briefly for manager.done (initial workspace list). */
	pfd.fd = wl_display_get_fd(b->display);
	pfd.events = POLLIN;
	while (!b->ready && waited < 1000) {
		if (wl_display_flush(b->display) < 0 && errno != EAGAIN) {
			break;
		}
		if (poll(&pfd, 1, 100) > 0 && (pfd.revents & POLLIN)) {
			if (wl_display_dispatch(b->display) < 0) {
				workspace_bridge_destroy(b);
				return -1;
			}
		}
		waited += 100;
	}
	if (!b->ready) {
		log_msg("workspace: timed out waiting for initial state");
		workspace_bridge_destroy(b);
		return -1;
	}
	*out = b;
	return 0;
}

int workspace_bridge_fd(struct workspace_bridge *bridge)
{
	return bridge != NULL && bridge->display != NULL ?
		wl_display_get_fd(bridge->display) : -1;
}

int workspace_bridge_dispatch(struct workspace_bridge *bridge)
{
	if (bridge == NULL || bridge->display == NULL) {
		return -1;
	}
	return wl_display_dispatch(bridge->display) < 0 ? -1 : 0;
}

int workspace_bridge_flush(struct workspace_bridge *bridge)
{
	if (bridge == NULL || bridge->display == NULL) {
		return -1;
	}
	return wl_display_flush(bridge->display) < 0 && errno != EAGAIN ?
		-1 : 0;
}

void workspace_bridge_destroy(struct workspace_bridge *bridge)
{
	int i;

	if (bridge == NULL) {
		return;
	}
	for (i = 0; i < bridge->count; i++) {
		if (bridge->entries[i].handle != NULL) {
			ext_workspace_handle_v1_destroy(
				bridge->entries[i].handle);
		}
		free(bridge->entries[i].name);
	}
	if (bridge->manager != NULL) {
		ext_workspace_manager_v1_destroy(bridge->manager);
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
