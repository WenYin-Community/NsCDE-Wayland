/*
 * StatusNotifierItem host + watcher (Phase 4).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _GNU_SOURCE

#include "sni.h"

#include <gio/gio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_ITEMS 32
#define WATCHER_NAME "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define ITEM_INTERFACE "org.kde.StatusNotifierItem"

static const char watcher_xml[] =
	"<node>"
	"  <interface name='org.kde.StatusNotifierWatcher'>"
	"    <method name='RegisterStatusNotifierItem'>"
	"      <arg type='s' direction='in' name='service'/>"
	"    </method>"
	"    <method name='RegisterStatusNotifierHost'>"
	"      <arg type='s' direction='in' name='service'/>"
	"    </method>"
	"    <property name='RegisteredStatusNotifierItems' type='as'"
	"              access='read'/>"
	"    <property name='IsStatusNotifierHostRegistered' type='b'"
	"              access='read'/>"
	"    <property name='ProtocolVersion' type='i' access='read'/>"
	"    <signal name='StatusNotifierItemRegistered'>"
	"      <arg type='s' name='service'/>"
	"    </signal>"
	"    <signal name='StatusNotifierItemUnregistered'>"
	"      <arg type='s' name='service'/>"
	"    </signal>"
	"    <signal name='StatusNotifierHostRegistered'/>"
	"  </interface>"
	"</node>";

struct sni_host;

struct sni_item {
	struct sni_host *host;
	char service[256];
	char bus_name[256];
	char path[256];
	GDBusProxy *proxy;
	char title[256];
	cairo_surface_t *icon;
	int icon_w;
	int icon_h;
	guint props_handler;
};

struct sni_host {
	GDBusConnection *connection;
	guint registration_id;
	guint owner_id;
	GDBusNodeInfo *node_info;
	int name_acquired;
	int host_registered;
	struct sni_item items[MAX_ITEMS];
	int count;
	char pending[MAX_ITEMS][256];
	int npending;
	int dirty;
	void (*on_change)(void *data);
	void *data;
};

static void log_msg(const char *fmt, ...)
{
	va_list ap;

	fprintf(stderr, "nscde-paneld: sni: ");
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static cairo_surface_t *icon_from_pixmaps(GVariant *pixmaps, int *out_w,
	int *out_h)
{
	GVariantIter *iter;
	GVariant *data = NULL;
	gint32 width = 0;
	gint32 height = 0;
	gint32 w;
	gint32 h;
	GVariant *bytes;
	cairo_surface_t *surface;
	unsigned char *dst;
	int dst_stride;
	gsize size;
	const unsigned char *src;
	int x;
	int y;

	if (pixmaps == NULL) {
		return NULL;
	}
	g_variant_get(pixmaps, "a(iiay)", &iter);
	while (g_variant_iter_next(iter, "(ii@ay)", &w, &h, &bytes)) {
		if (data == NULL && w > 0 && h > 0) {
			width = w;
			height = h;
			data = bytes;
		} else {
			g_variant_unref(bytes);
		}
	}
	g_variant_iter_free(iter);
	if (data == NULL) {
		return NULL;
	}
	size = g_variant_get_size(data);
	if (size < (gsize)width * (gsize)height * 4) {
		g_variant_unref(data);
		return NULL;
	}
	src = g_variant_get_data(data);
	surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width,
		height);
	dst = cairo_image_surface_get_data(surface);
	dst_stride = cairo_image_surface_get_stride(surface);
	for (y = 0; y < height; y++) {
		for (x = 0; x < width; x++) {
			const unsigned char *sp = src +
				((size_t)y * width + x) * 4;
			unsigned char a = sp[0];
			unsigned char r = sp[1];
			unsigned char g = sp[2];
			unsigned char b = sp[3];
			unsigned int v = ((unsigned int)a << 24) |
				((unsigned int)(r * a / 255) << 16) |
				((unsigned int)(g * a / 255) << 8) |
				(unsigned int)(b * a / 255);

			*(unsigned int *)(dst + y * dst_stride + x * 4) = v;
		}
	}
	cairo_surface_mark_dirty(surface);
	g_variant_unref(data);
	if (out_w != NULL) {
		*out_w = width;
	}
	if (out_h != NULL) {
		*out_h = height;
	}
	return surface;
}

static void item_refresh(struct sni_item *item)
{
	GVariant *value;
	cairo_surface_t *icon = NULL;
	int icon_w = 0;
	int icon_h = 0;

	value = g_dbus_proxy_get_cached_property(item->proxy, "Title");
	if (value != NULL) {
		snprintf(item->title, sizeof(item->title), "%s",
			g_variant_get_string(value, NULL));
		g_variant_unref(value);
	}
	value = g_dbus_proxy_get_cached_property(item->proxy, "IconPixmap");
	if (value != NULL) {
		icon = icon_from_pixmaps(value, &icon_w, &icon_h);
		g_variant_unref(value);
	}
	if (icon != NULL) {
		if (item->icon != NULL) {
			cairo_surface_destroy(item->icon);
		}
		item->icon = icon;
		item->icon_w = icon_w;
		item->icon_h = icon_h;
	}
	item->host->dirty = 1;
	if (item->host->on_change != NULL) {
		item->host->on_change(item->host->data);
	}
}

static void on_props_changed(GDBusProxy *proxy,
	GVariant *changed_properties,
	const gchar *const *invalidated_properties, gpointer data)
{
	struct sni_item *item = data;

	(void)proxy;
	(void)changed_properties;
	(void)invalidated_properties;
	item_refresh(item);
}

static void sni_add_item(struct sni_host *host, const char *service)
{
	struct sni_item *item;
	const char *slash;
	GError *error = NULL;
	GDBusProxy *proxy;
	int i;

	for (i = 0; i < host->count; i++) {
		if (strcmp(host->items[i].service, service) == 0) {
			item_refresh(&host->items[i]);
			return;
		}
	}
	if (host->count >= MAX_ITEMS) {
		log_msg("too many items, ignoring %s", service);
		return;
	}
	item = &host->items[host->count];
	memset(item, 0, sizeof(*item));
	item->host = host;
	snprintf(item->service, sizeof(item->service), "%s", service);
	slash = strchr(service, '/');
	if (slash != NULL) {
		snprintf(item->bus_name, sizeof(item->bus_name), "%.*s",
			(int)(slash - service), service);
		snprintf(item->path, sizeof(item->path), "%s", slash);
	} else {
		snprintf(item->bus_name, sizeof(item->bus_name), "%s",
			service);
		snprintf(item->path, sizeof(item->path),
			"/StatusNotifierItem");
	}
	proxy = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SESSION,
		G_DBUS_PROXY_FLAGS_NONE, NULL, item->bus_name, item->path,
		ITEM_INTERFACE, NULL, &error);
	if (proxy == NULL) {
		log_msg("cannot connect item %s: %s", service,
			error != NULL ? error->message : "unknown");
		if (error != NULL) {
			g_error_free(error);
		}
		return;
	}
	item->proxy = proxy;
	item->props_handler = g_signal_connect(proxy, "g-properties-changed",
		G_CALLBACK(on_props_changed), item);
	host->count++;
	item_refresh(item);
	log_msg("item '%s' registered (%s, %dx%d icon)", item->title,
		service, item->icon_w, item->icon_h);
}

static void on_name_acquired(GDBusConnection *connection,
	const gchar *name, gpointer data)
{
	struct sni_host *host = data;

	(void)connection;
	host->name_acquired = 1;
	host->host_registered = 1;
	host->dirty = 1;
	g_dbus_connection_emit_signal(host->connection, NULL, WATCHER_PATH,
		"org.kde.StatusNotifierWatcher",
		"StatusNotifierHostRegistered", NULL, NULL);
	log_msg("host registered on %s", name);
}

static void on_name_lost(GDBusConnection *connection, const gchar *name,
	gpointer data)
{
	(void)connection;
	(void)name;
	(void)data;
	log_msg("watcher name is owned by another process");
}

static void watcher_method_call(GDBusConnection *connection,
	const gchar *sender, const gchar *object_path,
	const gchar *interface_name, const gchar *method_name,
	GVariant *parameters, GDBusMethodInvocation *invocation,
	gpointer data)
{
	struct sni_host *host = data;
	const char *service = NULL;

	(void)connection;
	(void)sender;
	(void)object_path;
	(void)interface_name;
	if (strcmp(method_name, "RegisterStatusNotifierItem") == 0) {
		int i;
		int known = 0;

		g_variant_get(parameters, "(&s)", &service);
		for (i = 0; i < host->npending; i++) {
			if (strcmp(host->pending[i], service) == 0) {
				known = 1;
			}
		}
		if (!known && host->npending < MAX_ITEMS) {
			snprintf(host->pending[host->npending],
				sizeof(host->pending[0]), "%s", service);
			host->npending++;
		}
		g_dbus_connection_emit_signal(host->connection, NULL,
			WATCHER_PATH, "org.kde.StatusNotifierWatcher",
			"StatusNotifierItemRegistered",
			g_variant_new("(s)", service), NULL);
		g_dbus_method_invocation_return_value(invocation, NULL);
		return;
	}
	if (strcmp(method_name, "RegisterStatusNotifierHost") == 0) {
		g_variant_get(parameters, "(&s)", &service);
		host->host_registered = 1;
		g_dbus_connection_emit_signal(host->connection, NULL,
			WATCHER_PATH, "org.kde.StatusNotifierWatcher",
			"StatusNotifierHostRegistered", NULL, NULL);
		log_msg("host registered by %s", service);
		g_dbus_method_invocation_return_value(invocation, NULL);
		return;
	}
	g_dbus_method_invocation_return_dbus_error(invocation,
		"org.freedesktop.DBus.Error.UnknownMethod", method_name);
}

static GVariant *watcher_get_property(GDBusConnection *connection,
	const gchar *sender, const gchar *object_path,
	const gchar *interface_name, const gchar *property_name,
	GError **error, gpointer data)
{
	struct sni_host *host = data;
	const gchar *services[MAX_ITEMS];
	int i;

	(void)connection;
	(void)sender;
	(void)object_path;
	(void)interface_name;
	(void)error;
	if (strcmp(property_name, "RegisteredStatusNotifierItems") == 0) {
		for (i = 0; i < host->count; i++) {
			services[i] = host->items[i].service;
		}
		return g_variant_new_strv(services, host->count);
	}
	if (strcmp(property_name, "IsStatusNotifierHostRegistered") == 0) {
		return g_variant_new_boolean(host->host_registered);
	}
	if (strcmp(property_name, "ProtocolVersion") == 0) {
		return g_variant_new_int32(0);
	}
	return NULL;
}

static const GDBusInterfaceVTable watcher_vtable = {
	.method_call = watcher_method_call,
	.get_property = watcher_get_property,
	.set_property = NULL,
};

int sni_host_init(struct sni_host **out, void (*on_change)(void *data),
	void *data)
{
	struct sni_host *host;
	GError *error = NULL;
	guint registration;
	int i;

	if (out == NULL) {
		return -1;
	}
	*out = NULL;
	host = calloc(1, sizeof(*host));
	if (host == NULL) {
		return -1;
	}
	host->on_change = on_change;
	host->data = data;
	host->connection = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
	if (host->connection == NULL) {
		log_msg("no session bus: %s",
			error != NULL ? error->message : "unknown");
		if (error != NULL) {
			g_error_free(error);
		}
		free(host);
		return -1;
	}
	host->node_info = g_dbus_node_info_new_for_xml(watcher_xml, &error);
	if (host->node_info == NULL) {
		log_msg("cannot parse watcher interface: %s",
			error != NULL ? error->message : "unknown");
		if (error != NULL) {
			g_error_free(error);
		}
		sni_host_destroy(host);
		return -1;
	}
	registration = g_dbus_connection_register_object(host->connection,
		WATCHER_PATH, host->node_info->interfaces[0],
		&watcher_vtable, host, NULL, &error);
	if (registration == 0) {
		log_msg("cannot register watcher object: %s",
			error != NULL ? error->message : "unknown");
		if (error != NULL) {
			g_error_free(error);
		}
		sni_host_destroy(host);
		return -1;
	}
	host->registration_id = registration;
	host->owner_id = g_bus_own_name_on_connection(host->connection,
		WATCHER_NAME, G_BUS_NAME_OWNER_FLAGS_NONE, on_name_acquired,
		on_name_lost, host, NULL);
	for (i = 0; i < 100 && !host->name_acquired; i++) {
		while (g_main_context_iteration(NULL, FALSE)) {
		}
		usleep(10000);
	}
	if (!host->name_acquired) {
		log_msg("cannot own %s", WATCHER_NAME);
		sni_host_destroy(host);
		return -1;
	}
	log_msg("watcher ready (%s)", WATCHER_NAME);
	*out = host;
	return 0;
}

void sni_host_iterate(struct sni_host *host)
{
	if (host == NULL) {
		return;
	}
	while (g_main_context_iteration(NULL, FALSE)) {
	}
	/*
	 * Item proxies are created here, not inside the watcher method
	 * handler: the item's own synchronous Register call would otherwise
	 * block its main loop and our GetAll would deadlock.
	 */
	while (host->npending > 0) {
		char service[256];

		snprintf(service, sizeof(service), "%s", host->pending[0]);
		memmove(host->pending[0], host->pending[1],
			(size_t)(host->npending - 1) * sizeof(host->pending[0]));
		host->npending--;
		sni_add_item(host, service);
	}
}

int sni_host_take_dirty(struct sni_host *host)
{
	int dirty;

	if (host == NULL) {
		return 0;
	}
	dirty = host->dirty;
	host->dirty = 0;
	return dirty;
}

int sni_host_count(struct sni_host *host)
{
	return host != NULL ? host->count : 0;
}

const char *sni_host_title(struct sni_host *host, int index)
{
	if (host == NULL || index < 0 || index >= host->count) {
		return "";
	}
	return host->items[index].title;
}

cairo_surface_t *sni_host_icon(struct sni_host *host, int index)
{
	if (host == NULL || index < 0 || index >= host->count) {
		return NULL;
	}
	return host->items[index].icon;
}

int sni_host_icon_size(struct sni_host *host, int index, int *width,
	int *height)
{
	if (host == NULL || index < 0 || index >= host->count) {
		return -1;
	}
	if (width != NULL) {
		*width = host->items[index].icon_w;
	}
	if (height != NULL) {
		*height = host->items[index].icon_h;
	}
	return 0;
}

void sni_host_activate(struct sni_host *host, int index)
{
	struct sni_item *item;

	if (host == NULL || index < 0 || index >= host->count) {
		return;
	}
	item = &host->items[index];
	if (item->proxy == NULL) {
		return;
	}
	log_msg("activate '%s'", item->title);
	g_dbus_proxy_call(item->proxy, "Activate",
		g_variant_new("(ii)", 0, 0), G_DBUS_CALL_FLAGS_NONE, -1,
		NULL, NULL, NULL);
}

void sni_host_destroy(struct sni_host *host)
{
	int i;

	if (host == NULL) {
		return;
	}
	for (i = 0; i < host->count; i++) {
		if (host->items[i].props_handler != 0) {
			g_signal_handler_disconnect(host->items[i].proxy,
				host->items[i].props_handler);
		}
		if (host->items[i].proxy != NULL) {
			g_object_unref(host->items[i].proxy);
		}
		if (host->items[i].icon != NULL) {
			cairo_surface_destroy(host->items[i].icon);
		}
	}
	if (host->owner_id != 0) {
		g_bus_unown_name(host->owner_id);
	}
	if (host->registration_id != 0) {
		g_dbus_connection_unregister_object(host->connection,
			host->registration_id);
	}
	if (host->node_info != NULL) {
		g_dbus_node_info_unref(host->node_info);
	}
	if (host->connection != NULL) {
		g_object_unref(host->connection);
	}
	free(host);
}
