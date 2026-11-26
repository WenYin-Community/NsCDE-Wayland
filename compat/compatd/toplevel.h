/*
 * wlr-foreign-toplevel-management bridge for compatd (Phase 4).
 *
 * compatd tracks the compositor's toplevel list (title/app_id/state) and
 * reports a compact summary whenever the list changes. compatd forwards
 * it to modules as M_STRING "ToplevelList <count> <title>|...", making
 * the list available to FvwmScript through LastString.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef COMPAT_TOPLEVEL_H
#define COMPAT_TOPLEVEL_H

#include <stddef.h>

struct toplevel_bridge;

int toplevel_bridge_init(struct toplevel_bridge **out,
	void (*on_change)(void *data, int count, const char *summary),
	void *data);

int toplevel_bridge_fd(struct toplevel_bridge *bridge);
int toplevel_bridge_dispatch(struct toplevel_bridge *bridge);
int toplevel_bridge_flush(struct toplevel_bridge *bridge);
void toplevel_bridge_destroy(struct toplevel_bridge *bridge);

/* Rebuild the current summary (used when a module starts). */
void toplevel_bridge_snapshot(struct toplevel_bridge *bridge, char *out,
	size_t outsz, int *count);

#endif /* COMPAT_TOPLEVEL_H */
