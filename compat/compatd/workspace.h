/*
 * ext-workspace bridge for compatd (Phase 4).
 *
 * compatd connects to the running compositor as a Wayland client, binds
 * ext_workspace_manager_v1 and maps the active workspace handle to the
 * fvwm desk number. Changes are reported through a callback so compatd
 * can update $[desk.n] and broadcast M_NEW_DESK to every module.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef COMPAT_WORKSPACE_H
#define COMPAT_WORKSPACE_H

#include <stddef.h>

struct workspace_bridge;

/*
 * Connect and bind ext-workspace. Returns 0 when the manager is
 * available, -1 otherwise (the bridge stays unusable). on_change is
 * called with the 0-based active workspace index (desk.n) and the number
 * of live workspaces; it may be called during init for the initial
 * state.
 */
int workspace_bridge_init(struct workspace_bridge **out,
	void (*on_change)(void *data, int desk, int count), void *data);

int workspace_bridge_fd(struct workspace_bridge *bridge);

/* Dispatch pending Wayland events. Returns 0 on success, -1 when the
 * connection is gone (the bridge is then unusable). */
int workspace_bridge_dispatch(struct workspace_bridge *bridge);

int workspace_bridge_flush(struct workspace_bridge *bridge);

void workspace_bridge_destroy(struct workspace_bridge *bridge);

#endif /* COMPAT_WORKSPACE_H */
