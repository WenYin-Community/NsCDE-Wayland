/*
 * sniitem — minimal StatusNotifierItem for compat tests (P4-4).
 *
 * Owns org.nscde.TestItem, exports /StatusNotifierItem with a red
 * 16x16 IconPixmap and registers with org.kde.StatusNotifierWatcher.
 * Activate calls append to $SNI_ITEM_MARKER (if set).
 *
 * Usage: sniitem [--run-ms M] [--marker PATH]
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#define _GNU_SOURCE

#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ITEM_NAME "org.nscde.TestItem"
#define ITEM_PATH "/StatusNotifierItem"
#define ITEM_INTERFACE "org.kde.StatusNotifierItem"
#define WATCHER_NAME "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"

static const char item_xml[] =
	"<node>"
	"  <interface name='org.kde.StatusNotifierItem'>"
	"    <property name='Id' type='s' access='read'/>"
	"    <property name='Title' type='s' access='read'/>"
	"    <property name='Status' type='s' access='read'/>"
	"    <property name='IconName' type='s' access='read'/>"
	"    <property name='IconPixmap' type='a(iiay)' access='read'/>"
	"    <property name='ItemIsMenu' type='b' access='read'/>"
	"    <property name='Menu' type='o' access='read'/>"
	"    <method name='Activate'>"
	"      <arg type='i' direction='in'/><arg type='i' direction='in'/>"
	"    </method>"
	"    <method name='SecondaryActivate'>"
	"      <arg type='i' direction='in'/><arg type='i' direction='in'/>"
	"    </method>"
	"    <method name='ContextMenu'>"
	"      <arg type='i' direction='in'/><arg type='i' direction='in'/>"
	"    </method>"
	"    <signal name='NewIcon'/>"
	"    <signal name='NewTitle'/>"
	"    <signal name='NewStatus'><arg type='s'/></signal>"
	"  </interface>"
	"</node>";

static const char *marker_path;
static int name_acquired;

static void write_marker(void)
{
	FILE *fp;

	if (marker_path == NULL) {
		return;
	}
	fp = fopen(marker_path, "a");
	if (fp != NULL) {
		fprintf(fp, "activated\n");
		fclose(fp);
	}
}

static GVariant *icon_pixmap(void)
{
	unsigned char pixels[16 * 16 * 4];
	GVariantBuilder builder;
	GVariant *bytes;
	GBytes *block;
	int i;

	for (i = 0; i < 16 * 16; i++) {
		pixels[i * 4 + 0] = 255; /* A */
		pixels[i * 4 + 1] = 200; /* R */
		pixels[i * 4 + 2] = 40;  /* G */
		pixels[i * 4 + 3] = 40;  /* B */
	}
	block = g_bytes_new(pixels, sizeof(pixels));
	bytes = g_variant_new_from_bytes(G_VARIANT_TYPE("ay"), block, TRUE);
	g_bytes_unref(block);
	g_variant_builder_init(&builder, G_VARIANT_TYPE("a(iiay)"));
	g_variant_builder_add(&builder, "(ii@ay)", 16, 16, bytes);
	return g_variant_builder_end(&builder);
}

static GVariant *item_get_property(GDBusConnection *connection,
	const gchar *sender, const gchar *object_path,
	const gchar *interface_name, const gchar *property_name,
	GError **error, gpointer data)
{
	(void)connection;
	(void)sender;
	(void)object_path;
	(void)interface_name;
	(void)error;
	(void)data;
	if (strcmp(property_name, "Id") == 0) {
		return g_variant_new_string("nscde-test-item");
	}
	if (strcmp(property_name, "Title") == 0) {
		return g_variant_new_string("SNI Test Item");
	}
	if (strcmp(property_name, "Status") == 0) {
		return g_variant_new_string("Active");
	}
	if (strcmp(property_name, "IconName") == 0) {
		return g_variant_new_string("test-item");
	}
	if (strcmp(property_name, "IconPixmap") == 0) {
		return icon_pixmap();
	}
	if (strcmp(property_name, "ItemIsMenu") == 0) {
		return g_variant_new_boolean(FALSE);
	}
	if (strcmp(property_name, "Menu") == 0) {
		return g_variant_new_object_path("/NO_DBUSMENU");
	}
	return NULL;
}

static void item_method_call(GDBusConnection *connection,
	const gchar *sender, const gchar *object_path,
	const gchar *interface_name, const gchar *method_name,
	GVariant *parameters, GDBusMethodInvocation *invocation,
	gpointer data)
{
	(void)connection;
	(void)sender;
	(void)object_path;
	(void)interface_name;
	(void)parameters;
	(void)data;
	if (strcmp(method_name, "Activate") == 0) {
		fprintf(stderr, "sniitem: Activate called\n");
		write_marker();
		g_dbus_method_invocation_return_value(invocation, NULL);
		return;
	}
	if (strcmp(method_name, "SecondaryActivate") == 0 ||
	    strcmp(method_name, "ContextMenu") == 0) {
		g_dbus_method_invocation_return_value(invocation, NULL);
		return;
	}
	g_dbus_method_invocation_return_dbus_error(invocation,
		"org.freedesktop.DBus.Error.UnknownMethod", method_name);
}

static const GDBusInterfaceVTable item_vtable = {
	.method_call = item_method_call,
	.get_property = item_get_property,
	.set_property = NULL,
};

static void on_name_acquired(GDBusConnection *connection,
	const gchar *name, gpointer data)
{
	(void)connection;
	(void)name;
	(void)data;
	name_acquired = 1;
}

static void on_name_lost(GDBusConnection *connection, const gchar *name,
	gpointer data)
{
	(void)connection;
	(void)name;
	(void)data;
	fprintf(stderr, "sniitem: cannot own %s\n", ITEM_NAME);
}

static int pump_until_acquired(void)
{
	int i;

	for (i = 0; i < 100 && !name_acquired; i++) {
		while (g_main_context_iteration(NULL, FALSE)) {
		}
		usleep(10000);
	}
	return name_acquired ? 0 : -1;
}

int main(int argc, char **argv)
{
	int run_ms = 2500;
	GError *error = NULL;
	GDBusConnection *connection;
	GDBusNodeInfo *node_info;
	GDBusProxy *watcher;
	GVariant *reply;
	guint registration;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--run-ms") == 0 && i + 1 < argc) {
			run_ms = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--marker") == 0 && i + 1 < argc) {
			marker_path = argv[++i];
		}
	}
	connection = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
	if (connection == NULL) {
		fprintf(stderr, "sniitem: no session bus: %s\n",
			error != NULL ? error->message : "unknown");
		return 1;
	}
	node_info = g_dbus_node_info_new_for_xml(item_xml, &error);
	if (node_info == NULL) {
		fprintf(stderr, "sniitem: bad XML: %s\n",
			error != NULL ? error->message : "unknown");
		return 1;
	}
	registration = g_dbus_connection_register_object(connection,
		ITEM_PATH, node_info->interfaces[0], &item_vtable, NULL,
		NULL, &error);
	if (registration == 0) {
		fprintf(stderr, "sniitem: register failed: %s\n",
			error != NULL ? error->message : "unknown");
		return 1;
	}
	g_bus_own_name_on_connection(connection, ITEM_NAME,
		G_BUS_NAME_OWNER_FLAGS_NONE, on_name_acquired, on_name_lost,
		NULL, NULL);
	if (pump_until_acquired() != 0) {
		return 1;
	}
	watcher = g_dbus_proxy_new_for_bus_sync(G_BUS_TYPE_SESSION,
		G_DBUS_PROXY_FLAGS_NONE, NULL, WATCHER_NAME, WATCHER_PATH,
		WATCHER_NAME, NULL, &error);
	if (watcher == NULL) {
		fprintf(stderr, "sniitem: no watcher: %s\n",
			error != NULL ? error->message : "unknown");
		return 1;
	}
	reply = g_dbus_proxy_call_sync(watcher, "RegisterStatusNotifierItem",
		g_variant_new("(s)", ITEM_NAME), G_DBUS_CALL_FLAGS_NONE, 5000,
		NULL, &error);
	if (reply == NULL) {
		fprintf(stderr, "sniitem: register item failed: %s\n",
			error != NULL ? error->message : "unknown");
		return 1;
	}
	g_variant_unref(reply);
	fprintf(stderr, "sniitem: registered %s\n", ITEM_NAME);
	for (i = 0; i < run_ms / 20; i++) {
		while (g_main_context_iteration(NULL, FALSE)) {
		}
		usleep(20000);
	}
	g_object_unref(watcher);
	g_dbus_connection_unregister_object(connection, registration);
	g_dbus_node_info_unref(node_info);
	g_object_unref(connection);
	return 0;
}
