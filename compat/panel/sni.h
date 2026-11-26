/*
 * StatusNotifierItem host + watcher for the NsCDE Wayland panel (Phase 4).
 *
 * Implements org.kde.StatusNotifierWatcher on the session bus, registers
 * itself as the host and mirrors registered items (title/icon) so paneld
 * can render them and forward Activate calls.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef NSCDE_SNI_H
#define NSCDE_SNI_H

#include <cairo/cairo.h>

struct sni_host;

/* Returns 0 when the session bus is available and the watcher name is
 * owned; on_change is called (possibly from the GLib iteration) whenever
 * the item set or an item's icon/title changes. */
int sni_host_init(struct sni_host **out, void (*on_change)(void *data),
	void *data);
void sni_host_iterate(struct sni_host *host);
int sni_host_take_dirty(struct sni_host *host);
int sni_host_count(struct sni_host *host);
const char *sni_host_title(struct sni_host *host, int index);
cairo_surface_t *sni_host_icon(struct sni_host *host, int index);
int sni_host_icon_size(struct sni_host *host, int index, int *width,
	int *height);
void sni_host_activate(struct sni_host *host, int index);
void sni_host_destroy(struct sni_host *host);

#endif /* NSCDE_SNI_H */
