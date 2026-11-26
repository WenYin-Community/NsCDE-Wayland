/*
 * wsprobe — ext-workspace-v1 probe for the NsCDE Wayland compat layer.
 *
 * Phase 0 acceptance tool. Verifies what the compositor (labwc) actually
 * exposes: number of workspace handles, their names, capabilities and
 * active state, and whether activate requests produce state events.
 *
 * Usage:
 *   wsprobe                 # listen for the initial state, print, exit
 *   wsprobe --activate N    # activate workspace index N, print the change
 *   wsprobe --wait-ms M     # event wait budget (default 2000)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "ext-workspace-v1-client-protocol.h"

#define MAX_WORKSPACES 64

struct workspace_entry {
	struct ext_workspace_handle_v1 *handle;
	char *name;
	unsigned int state;
	unsigned int caps;
};

static struct ext_workspace_manager_v1 *manager;
static struct workspace_entry workspaces[MAX_WORKSPACES];
static int nworkspaces;
static int initial_done;
static int changed;
static int want_activate = -1;

static int now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static struct workspace_entry *entry_for(
	struct ext_workspace_handle_v1 *handle)
{
	int i;

	for (i = 0; i < nworkspaces; i++) {
		if (workspaces[i].handle == handle) {
			return &workspaces[i];
		}
	}
	if (nworkspaces >= MAX_WORKSPACES) {
		return NULL;
	}
	workspaces[nworkspaces].handle = handle;
	workspaces[nworkspaces].name = NULL;
	workspaces[nworkspaces].state = 0;
	workspaces[nworkspaces].caps = 0;
	return &workspaces[nworkspaces++];
}

static void on_workspace_id(void *data, struct ext_workspace_handle_v1 *handle,
	const char *id)
{
	(void)data;
	(void)handle;
	(void)id;
}

static void on_workspace_name(void *data,
	struct ext_workspace_handle_v1 *handle, const char *name)
{
	struct workspace_entry *e = entry_for(handle);

	(void)data;
	if (e == NULL) {
		return;
	}
	free(e->name);
	e->name = name != NULL ? strdup(name) : NULL;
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
	struct workspace_entry *e = entry_for(handle);

	(void)data;
	if (e == NULL) {
		return;
	}
	e->state = state;
	changed = 1;
}

static void on_workspace_caps(void *data,
	struct ext_workspace_handle_v1 *handle, uint32_t caps)
{
	struct workspace_entry *e = entry_for(handle);

	(void)data;
	if (e == NULL) {
		return;
	}
	e->caps = caps;
}

static void on_workspace_removed(void *data,
	struct ext_workspace_handle_v1 *handle)
{
	struct workspace_entry *e = entry_for(handle);

	(void)data;
	if (e != NULL) {
		e->handle = NULL;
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
	(void)data;
	(void)group;
	entry_for(handle);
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
	struct ext_workspace_manager_v1 *mgr,
	struct ext_workspace_group_handle_v1 *group)
{
	(void)data;
	(void)mgr;
	ext_workspace_group_handle_v1_add_listener(group, &group_listener, NULL);
}

static void on_manager_workspace(void *data,
	struct ext_workspace_manager_v1 *mgr,
	struct ext_workspace_handle_v1 *handle)
{
	(void)data;
	(void)mgr;
	ext_workspace_handle_v1_add_listener(handle, &workspace_listener, NULL);
	entry_for(handle);
}

static void on_manager_done(void *data, struct ext_workspace_manager_v1 *mgr)
{
	(void)data;
	(void)mgr;
	initial_done = 1;
}

static void on_manager_finished(void *data,
	struct ext_workspace_manager_v1 *mgr)
{
	(void)data;
	ext_workspace_manager_v1_destroy(mgr);
	manager = NULL;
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
	(void)data;
	(void)version;
	if (strcmp(interface, ext_workspace_manager_v1_interface.name) == 0) {
		manager = wl_registry_bind(registry, name,
			&ext_workspace_manager_v1_interface, 1);
		ext_workspace_manager_v1_add_listener(manager,
			&manager_listener, NULL);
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

static int roundtrip(struct wl_display *display)
{
	if (wl_display_roundtrip(display) < 0) {
		fprintf(stderr, "wsprobe: roundtrip failed: %s\n",
			strerror(errno));
		return -1;
	}
	return 0;
}

/* Pump events until @predicate is true or @budget ms elapse. */
static int wait_for(struct wl_display *display, int *flag, int budget_ms)
{
	int deadline = now_ms() + budget_ms;

	while (!*flag) {
		struct pollfd pfd;
		int timeout;
		int rc;

		/* Make sure queued requests (e.g. the manager bind issued
		 * from the registry callback) reach the compositor before
		 * we block on the socket. */
		if (wl_display_flush(display) < 0 && errno != EAGAIN) {
			return -1;
		}
		timeout = deadline - now_ms();
		if (timeout <= 0) {
			return -1;
		}
		pfd.fd = wl_display_get_fd(display);
		pfd.events = POLLIN;
		rc = poll(&pfd, 1, timeout);
		if (rc < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		if (rc == 0) {
			return -1;
		}
		if (wl_display_dispatch(display) < 0) {
			return -1;
		}
	}
	return 0;
}

static void print_state(void)
{
	int i;
	int active = -1;

	printf("workspaces: %d\n", nworkspaces);
	for (i = 0; i < nworkspaces; i++) {
		int is_active = (workspaces[i].state &
			EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0;
		if (is_active) {
			active = i;
		}
		printf("  [%d] name=%s active=%s caps=%u\n", i,
			workspaces[i].name != NULL ? workspaces[i].name : "(null)",
			is_active ? "yes" : "no", workspaces[i].caps);
	}
	printf("active_index: %d\n", active);
}

int main(int argc, char **argv)
{
	struct wl_display *display;
	struct wl_registry *registry;
	int wait_ms = 2000;
	int rc = 1;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--activate") == 0 && i + 1 < argc) {
			want_activate = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--wait-ms") == 0 && i + 1 < argc) {
			wait_ms = atoi(argv[++i]);
		} else {
			fprintf(stderr, "usage: %s [--activate N] [--wait-ms M]\n",
				argv[0]);
			return 2;
		}
	}

	display = wl_display_connect(NULL);
	if (display == NULL) {
		fprintf(stderr, "wsprobe: cannot connect to Wayland display\n");
		return 1;
	}
	registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	if (roundtrip(display) < 0) {
		goto out;
	}
	if (manager == NULL) {
		fprintf(stderr,
			"wsprobe: compositor does not expose ext_workspace_manager_v1\n");
		goto out;
	}

	/* Wait for the initial manager.done. */
	if (wait_for(display, &initial_done, wait_ms) < 0) {
		fprintf(stderr, "wsprobe: timed out waiting for initial state\n");
		goto out;
	}
	print_state();

	if (want_activate >= 0) {
		if (want_activate >= nworkspaces ||
		    workspaces[want_activate].handle == NULL) {
			fprintf(stderr, "wsprobe: bad workspace index %d\n",
				want_activate);
			goto out;
		}
		if (!(workspaces[want_activate].caps &
		    EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_ACTIVATE)) {
			fprintf(stderr,
				"wsprobe: workspace %d lacks ACTIVATE capability\n",
				want_activate);
			goto out;
		}
		printf("activating workspace %d...\n", want_activate);
		ext_workspace_handle_v1_activate(
			workspaces[want_activate].handle);
		ext_workspace_manager_v1_commit(manager);
		changed = 0;
		if (wait_for(display, &changed, wait_ms) < 0) {
			fprintf(stderr,
				"wsprobe: no state event after activate\n");
			goto out;
		}
		/* Drain any remaining events in this batch. */
		while (wl_display_prepare_read(display) != 0) {
			if (wl_display_dispatch_pending(display) < 0) {
				goto out;
			}
		}
		wl_display_read_events(display);
		wl_display_dispatch_pending(display);
		print_state();
	}

	rc = 0;
out:
	if (manager != NULL) {
		ext_workspace_manager_v1_destroy(manager);
	}
	if (registry != NULL) {
		wl_registry_destroy(registry);
	}
	wl_display_flush(display);
	wl_display_disconnect(display);
	return rc;
}
