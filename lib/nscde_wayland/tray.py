#!/usr/bin/env python3

#
# This file is a part of the NsCDE - Not so Common Desktop Environment
# Licence: GPLv3
#

"""StatusNotifierItem tray host for nscde_paneld.

Implements the freedesktop StatusNotifier spec a.k.a. the KDE SNI
protocol on the session bus:

  - owns org.kde.StatusNotifierWatcher
  - exports the watcher interface (RegisterStatusNotifierItem,
    RegisterStatusNotifierHost, properties, signals)
  - registers itself as a host so items know their icons are shown
  - proxies each item's org.kde.StatusNotifierItem interface and tracks
    IconName / IconPixmap / NewIcon / NewStatus

Click handling is left to the panel (Activate / SecondaryActivate /
ContextMenu are exposed on TrayItem).
"""

import os

import gi

gi.require_version("Gtk", "3.0")
gi.require_version("GdkPixbuf", "2.0")

from gi.repository import GdkPixbuf, Gio, GLib, Gtk

WATCHER_NAME = "org.kde.StatusNotifierWatcher"
WATCHER_PATH = "/StatusNotifierWatcher"
ITEM_IFACE = "org.kde.StatusNotifierItem"

WATCHER_XML = """
<node>
  <interface name="org.kde.StatusNotifierWatcher">
    <method name="RegisterStatusNotifierItem">
      <arg name="service" type="s" direction="in"/>
    </method>
    <method name="RegisterStatusNotifierHost">
      <arg name="service" type="s" direction="in"/>
    </method>
    <property name="RegisteredStatusNotifierItems" type="as" access="read"/>
    <property name="IsStatusNotifierHostRegistered" type="b" access="read"/>
    <property name="ProtocolVersion" type="i" access="read"/>
    <signal name="StatusNotifierItemRegistered">
      <arg name="service" type="s"/>
    </signal>
    <signal name="StatusNotifierItemUnregistered">
      <arg name="service" type="s"/>
    </signal>
    <signal name="StatusNotifierHostRegistered"/>
  </interface>
</node>
"""

ITEM_XML = """
<node>
  <interface name="org.kde.StatusNotifierItem">
    <method name="Activate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="SecondaryActivate">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="ContextMenu">
      <arg name="x" type="i" direction="in"/>
      <arg name="y" type="i" direction="in"/>
    </method>
    <method name="Scroll">
      <arg name="delta" type="i" direction="in"/>
      <arg name="orientation" type="s" direction="in"/>
    </method>
    <property name="Category" type="s" access="read"/>
    <property name="Id" type="s" access="read"/>
    <property name="Title" type="s" access="read"/>
    <property name="Status" type="s" access="read"/>
    <property name="IconName" type="s" access="read"/>
    <property name="IconPixmap" type="a(iiay)" access="read"/>
    <property name="AttentionIconName" type="s" access="read"/>
    <property name="OverlayIconName" type="s" access="read"/>
    <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
    <signal name="NewIcon"/>
    <signal name="NewAttentionIcon"/>
    <signal name="NewTitle"/>
    <signal name="NewStatus">
      <arg name="status" type="s"/>
    </signal>
  </interface>
</node>
"""


def pixbuf_from_pixmap(pixmap, size=24):
    """Convert an SNI IconPixmap (a(iiay), ARGB32 big-endian) to a Pixbuf."""
    best = None
    for entry in pixmap:
        width, height, data = entry
        if best is None or width * height > best[0] * best[1]:
            best = (width, height, data)
    if best is None:
        return None
    width, height, data = best
    raw = bytes(data)
    if width <= 0 or height <= 0 or len(raw) != width * height * 4:
        return None
    buf = bytearray(width * height * 4)
    for i in range(width * height):
        a, r, g, b = raw[i * 4:i * 4 + 4]
        buf[i * 4] = r
        buf[i * 4 + 1] = g
        buf[i * 4 + 2] = b
        buf[i * 4 + 3] = a
    pixbuf = GdkPixbuf.Pixbuf.new_from_bytes(
        GLib.Bytes.new(bytes(buf)), GdkPixbuf.Colorspace.RGB,
        True, 8, width, height, width * 4
    )
    if (width, height) != (size, size):
        pixbuf = pixbuf.scale_simple(size, size, GdkPixbuf.InterpType.BILINEAR)
    return pixbuf


def pixbuf_from_icon_name(name, size=24):
    """Load an icon by theme name or absolute path."""
    if not name:
        return None
    if os.path.isabs(name) and os.path.exists(name):
        try:
            return GdkPixbuf.Pixbuf.new_from_file_at_scale(name, size, size, True)
        except GLib.Error:
            return None
    theme = Gtk.IconTheme.get_default()
    info = theme.lookup_icon(name, size, Gtk.IconLookupFlags.FORCE_SIZE)
    if info is not None:
        try:
            return info.load_icon()
        except GLib.Error:
            return None
    return None


class TrayItem:
    """Proxy for one org.kde.StatusNotifierItem."""

    def __init__(self, host, service, sender):
        self.host = host
        self.service = service
        self.pixbuf = None
        self.title = ""
        self.status = "Passive"
        self.proxy = None
        self._connect(service, sender)

    def _resolve_target(self, service, sender):
        # service can be an object path (use sender as bus name) or a
        # bus name (use the default object path).
        if service.startswith("/"):
            return (sender, service)
        return (service, "/StatusNotifierItem")

    def _connect(self, service, sender):
        bus_name, obj_path = self._resolve_target(service, sender)
        try:
            self.proxy = Gio.DBusProxy.new_sync(
                self.host.bus, Gio.DBusProxyFlags.DO_NOT_AUTO_START, None,
                bus_name, obj_path, ITEM_IFACE, None
            )
        except GLib.Error:
            return
        self.proxy.connect("g-properties-changed", self._on_properties)
        self.proxy.connect("g-signal", self._on_signal)
        self.refresh_icon()

    def _on_properties(self, proxy, changed, invalidated):
        self.refresh_icon()

    def _on_signal(self, proxy, sender_name, signal_name, parameters):
        if signal_name in ("NewIcon", "NewAttentionIcon"):
            self.refresh_icon()

    def refresh_icon(self, size=24):
        try:
            props = self.proxy.get_cached_property("IconPixmap")
            pixbuf = None
            if props is not None and props.n_children() > 0:
                pixbuf = pixbuf_from_pixmap(props, size)
            if pixbuf is None:
                name = self.proxy.get_cached_property("IconName")
                if name is not None:
                    pixbuf = pixbuf_from_icon_name(name.unpack(), size)
            self.pixbuf = pixbuf
        except Exception:
            self.pixbuf = None
        self.host.changed()

    def activate(self, x=0, y=0):
        self._call("Activate", x, y)

    def secondary_activate(self, x=0, y=0):
        self._call("SecondaryActivate", x, y)

    def context_menu(self, x=0, y=0):
        self._call("ContextMenu", x, y)

    def _call(self, method, x, y):
        if self.proxy is None:
            return
        try:
            self.proxy.call_sync(
                method, GLib.Variant("(ii)", (x, y)),
                Gio.DBusCallFlags.NONE, 1000, None
            )
        except GLib.Error:
            pass


class TrayHost:
    """Owns org.kde.StatusNotifierWatcher and collects tray items."""

    def __init__(self, on_changed):
        self.on_changed = on_changed
        self.items = []
        self.host_registered = False
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        node = Gio.DBusNodeInfo.new_for_xml(WATCHER_XML)
        self.reg_id = self.bus.register_object(
            WATCHER_PATH, node.interfaces[0],
            self._on_method, self._on_get_property, None
        )
        self.owner_id = Gio.bus_own_name_on_connection(
            self.bus, WATCHER_NAME, Gio.BusNameOwnerFlags.NONE,
            None, None
        )
        # Register ourselves as a host (needed by some items before they
        # publish their icons).
        self.bus.emit_signal(
            None, WATCHER_PATH, WATCHER_NAME,
            "StatusNotifierHostRegistered", None
        )

    def changed(self):
        try:
            self.on_changed()
        except Exception:
            pass

    def _on_method(self, connection, sender, object_path,
                   interface_name, method_name, parameters, invocation):
        if method_name == "RegisterStatusNotifierItem":
            service = parameters.unpack()[0]
            # Respond first, then create the proxy from the main loop.
            # Creating a GDBusProxy synchronously inside a D-Bus method
            # callback deadlocks the connection.
            invocation.return_value(None)
            GLib.idle_add(self.add_item, service, sender)
        elif method_name == "RegisterStatusNotifierHost":
            self.host_registered = True
            invocation.return_value(None)
        else:
            invocation.return_value(None)

    def _on_get_property(self, connection, sender, object_path,
                         interface_name, property_name):
        if property_name == "RegisteredStatusNotifierItems":
            return GLib.Variant("as", [i.service for i in self.items])
        if property_name == "IsStatusNotifierHostRegistered":
            return GLib.Variant("b", True)
        if property_name == "ProtocolVersion":
            return GLib.Variant("i", 0)
        return None

    def add_item(self, service, sender):
        item = TrayItem(self, service, sender)
        self.items.append(item)
        self.bus.emit_signal(
            None, WATCHER_PATH, WATCHER_NAME,
            "StatusNotifierItemRegistered", GLib.Variant("(s)", (service,))
        )
        self.changed()

    def remove_item(self, item):
        if item in self.items:
            self.items.remove(item)
            self.bus.emit_signal(
                None, WATCHER_PATH, WATCHER_NAME,
                "StatusNotifierItemUnregistered",
                GLib.Variant("(s)", (item.service,))
            )
            self.changed()
