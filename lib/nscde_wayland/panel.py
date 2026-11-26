#!/usr/bin/env python3

#
# This file is a part of the NsCDE - Not so Common Desktop Environment
# Licence: GPLv3
#

"""NsCDE Wayland front panel (nscde_paneld).

Self-drawn CDE-style panel using GTK3 + GtkLayerShell. Phase 3:
  - Motif 3D bevel buttons with the original FrontPanel icons
  - CDE pclock analog clock (hand geometry ported from
    src/pclock/src/Graphics.c UpdateClock) on the Fpclock.xpm dial
  - CDE MonthDay date card
Workspace buttons (ext-workspace), subpanels and the SNI tray are added
incrementally.

Colours follow the NsCDE preview (Broica palette):
  surface #999999, highlight #d2d2d3, shadow #4f4f50
"""

import json
import math
import os
import shlex
import signal
import subprocess
import sys
import xml.etree.ElementTree as ET

import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("GdkPixbuf", "2.0")
gi.require_version("GtkLayerShell", "0.1")

from gi.repository import Gdk, GdkPixbuf, GLib, Gtk, GtkLayerShell

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tray  # noqa: E402

WAYLAND_DATADIR = os.environ.get(
    "NSCDE_WAYLAND_DATADIR", "/usr/local/share/nscde-wayland"
)
ICON_DIR = os.environ.get(
    "NSCDE_WAYLAND_ICONS",
    os.path.join(WAYLAND_DATADIR, "icons"),
)
HOME = os.path.expanduser("~")

PANEL_HEIGHT = 79
BUTTON_SIZE = 56
ICON_SIZE = 44
BEVEL = 2

# Theme colours come from nscde-theme (theme.json). The defaults match
# the reference preview (Broica palette).
DEFAULT_THEME = {
    "surface": "#999999",
    "hi": "#d2d2d3",
    "sh": "#4f4f50",
    "card": "#d2d2d3",
    "active": "#eda870",
    "active_hi": "#f4c39a",
    "active_fg": "#ffffff",
    "fg": "#000000",
    "menu_bg": "#93abbf",
    "menu_active": "#4992a7",
}


def load_theme():
    path = os.path.join(HOME, ".NsCDE", "wayland", "theme.json")
    theme = dict(DEFAULT_THEME)
    try:
        with open(path, encoding="utf-8") as handle:
            data = json.load(handle)
        if isinstance(data, dict):
            for key in DEFAULT_THEME:
                if isinstance(data.get(key), str):
                    theme[key] = data[key]
    except (OSError, ValueError):
        pass
    return theme


def hex_rgb(value):
    value = value.lstrip("#")
    return tuple(int(value[i:i + 2], 16) for i in (0, 2, 4))


THEME = load_theme()
COL_SURFACE = hex_rgb(THEME["surface"])
COL_HI = hex_rgb(THEME["hi"])
COL_SH = hex_rgb(THEME["sh"])
COL_CARD = hex_rgb(THEME["card"])
COL_ACTIVE = hex_rgb(THEME["active"])
COL_ACTIVE_FG = hex_rgb(THEME["active_fg"])
COL_FG = hex_rgb(THEME["fg"])

# cairo constants (avoid a hard dependency on the cairo python module)
LINE_CAP_ROUND = 1


def rgb(color):
    return tuple(c / 255.0 for c in color)


def draw_bevel(cr, w, h, pressed=False):
    """Motif 3D bevel: light top/left, dark bottom/right (or inverted)."""
    cr.set_source_rgb(*rgb(COL_SURFACE))
    cr.rectangle(0, 0, w, h)
    cr.fill()
    if pressed:
        top, left, bottom, right = COL_SH, COL_SH, COL_HI, COL_HI
    else:
        top, left, bottom, right = COL_HI, COL_HI, COL_SH, COL_SH
    cr.set_source_rgb(*rgb(top))
    cr.rectangle(0, 0, w, BEVEL)
    cr.fill()
    cr.set_source_rgb(*rgb(left))
    cr.rectangle(0, 0, BEVEL, h)
    cr.fill()
    cr.set_source_rgb(*rgb(bottom))
    cr.rectangle(0, h - BEVEL, w, BEVEL)
    cr.fill()
    cr.set_source_rgb(*rgb(right))
    cr.rectangle(w - BEVEL, 0, BEVEL, h)
    cr.fill()


class MotifButton(Gtk.DrawingArea):
    """Raised Motif button with a CDE FrontPanel icon."""

    def __init__(self, icon_name, command=None, on_click=None):
        super().__init__()
        self.command = command
        self.on_click = on_click
        self.pressed = False
        self.set_size_request(BUTTON_SIZE, BUTTON_SIZE)
        self.set_can_focus(False)
        self.add_events(
            Gdk.EventMask.BUTTON_PRESS_MASK
            | Gdk.EventMask.BUTTON_RELEASE_MASK
        )
        self.connect("draw", self.on_draw)
        self.connect("button-press-event", self.on_press)
        self.connect("button-release-event", self.on_release)
        self.icon = None
        path = os.path.join(ICON_DIR, icon_name + ".png")
        if os.path.exists(path):
            self.icon = GdkPixbuf.Pixbuf.new_from_file_at_scale(
                path, ICON_SIZE, ICON_SIZE, True
            )

    def on_draw(self, widget, cr):
        w = widget.get_allocated_width()
        h = widget.get_allocated_height()
        draw_bevel(cr, w, h, self.pressed)
        if self.icon:
            cr.save()
            cr.translate((w - self.icon.get_width()) / 2,
                         (h - self.icon.get_height()) / 2)
            Gdk.cairo_set_source_pixbuf(cr, self.icon, 0, 0)
            cr.paint()
            cr.restore()
        return False

    def on_press(self, widget, event):
        if event.button == 1:
            self.pressed = True
            self.queue_draw()
            return True
        return False

    def on_release(self, widget, event):
        if event.button == 1 and self.pressed:
            self.pressed = False
            self.queue_draw()
            if self.on_click is not None:
                self.on_click(self)
            elif self.command:
                try:
                    subprocess.Popen(
                        self.command,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                    )
                except OSError as err:
                    print("nscde_paneld: cannot run %s: %s" % (self.command, err),
                          file=sys.stderr)
            return True
        return False


class AnalogClock(Gtk.DrawingArea):
    """CDE pclock analog clock.

    Dial: data/icons/NsCDE/Fpclock.xpm converted to PNG (64x64).
    Hand geometry ported from src/pclock/src/Graphics.c UpdateClock():

        hour:   angle = (pi/6) * h + (pi/360) * m
        minute: angle = (pi/30) * m
        second: angle = (pi/30) * s

        with  wsa = HAND_WIDTH * sin(angle)
              wca = HAND_WIDTH * cos(angle)
        tip   = (c + length*sin(angle),  c - length*cos(angle))
        base1 = (c - wsa + wca,          c + wca + wsa)
        base2 = (c - wsa - wca,          c + wca - wsa)

    The hands are filled triangles; the second hand is a thin round-capped
    line from the centre.
    """

    SIZE = 64
    HAND_WIDTH = 4
    HOUR_LEN = 16
    MINUTE_LEN = 22
    SECOND_LEN = 22
    HAND_COLOR = (0x00, 0x00, 0x00)
    SECOND_COLOR = (0xc0, 0x00, 0x00)

    def __init__(self):
        super().__init__()
        self.set_size_request(self.SIZE, self.SIZE)
        self.connect("draw", self.on_draw)
        GLib.timeout_add(1000, self.tick)
        self.dial = None
        path = os.path.join(ICON_DIR, "Fpclock.png")
        if os.path.exists(path):
            self.dial = GdkPixbuf.Pixbuf.new_from_file_at_scale(
                path, self.SIZE, self.SIZE, True
            )

    def tick(self):
        self.queue_draw()
        return True

    def _triangle_hand(self, cr, angle, length):
        c = self.SIZE / 2.0
        wsa = self.HAND_WIDTH * math.sin(angle)
        wca = self.HAND_WIDTH * math.cos(angle)
        tip_x = c + length * math.sin(angle)
        tip_y = c - length * math.cos(angle)
        b1_x, b1_y = c - wsa + wca, c + wca + wsa
        b2_x, b2_y = c - wsa - wca, c + wca - wsa
        cr.move_to(tip_x, tip_y)
        cr.line_to(b1_x, b1_y)
        cr.line_to(b2_x, b2_y)
        cr.close_path()
        cr.fill()

    def on_draw(self, widget, cr):
        if self.dial:
            Gdk.cairo_set_source_pixbuf(cr, self.dial, 0, 0)
            cr.paint()
        else:
            cr.set_source_rgb(*rgb(COL_CARD))
            cr.rectangle(0, 0, self.SIZE, self.SIZE)
            cr.fill()

        now = GLib.DateTime.new_now_local()
        h = now.get_hour() % 12
        m = now.get_minute()
        s = now.get_second()

        cr.set_source_rgb(*rgb(self.HAND_COLOR))
        self._triangle_hand(
            cr, (math.pi / 6.0) * h + (math.pi / 360.0) * m, self.HOUR_LEN
        )
        self._triangle_hand(cr, (math.pi / 30.0) * m, self.MINUTE_LEN)

        angle = (math.pi / 30.0) * s
        c = self.SIZE / 2.0
        cr.set_source_rgb(*rgb(self.SECOND_COLOR))
        cr.set_line_width(1.0)
        cr.set_line_cap(LINE_CAP_ROUND)
        cr.move_to(c, c)
        cr.line_to(c + self.SECOND_LEN * math.sin(angle),
                   c - self.SECOND_LEN * math.cos(angle))
        cr.stroke()
        return False


class MonthDayField(Gtk.DrawingArea):
    """CDE MonthDay applet: light card with month abbreviation and day."""

    WIDTH = 56
    HEIGHT = 56

    def __init__(self):
        super().__init__()
        self.set_size_request(self.WIDTH, self.HEIGHT)
        self.connect("draw", self.on_draw)
        GLib.timeout_add(60000, self.tick)

    def tick(self):
        self.queue_draw()
        return True

    def on_draw(self, widget, cr):
        w = widget.get_allocated_width()
        h = widget.get_allocated_height()
        draw_bevel(cr, w, h)

        inner = BEVEL + 1
        cr.set_source_rgb(*rgb(COL_CARD))
        cr.rectangle(inner, inner, w - 2 * inner, h - 2 * inner)
        cr.fill()

        now = GLib.DateTime.new_now_local()
        cr.set_source_rgb(*rgb(COL_FG))
        cr.select_font_face("sans", 0, 0)

        cr.set_font_size(11)
        month = now.format("%b")
        ext = cr.text_extents(month)
        cr.move_to((w - ext.width) / 2, inner + 14)
        cr.show_text(month)

        cr.set_font_size(20)
        day = now.format("%d")
        ext = cr.text_extents(day)
        cr.move_to((w - ext.width) / 2, inner + 38)
        cr.show_text(day)
        return False


# infostore variables used by Subpanels.actions -> Wayland equivalents
INFOSTORE_ENV = {
    "terminal": "xterm",
    "filemgr": "xdg-open",
    "browser": "xdg-open",
    "xeditor": "xdg-open",
    "printmgr": "xdg-open",
}


def clean_label(text):
    """Strip NsCDE gettext placeholders: $[gt.Name] -> Name."""
    text = text.strip()
    if text.startswith("$[gt.") and text.endswith("]"):
        return text[5:-1]
    return text


def wayland_cmd(raw):
    """Translate an X11/FVWM action into a command list (or None)."""
    raw = raw.strip()
    if raw.startswith("nscde_fvwmclnt"):
        inner = raw[len("nscde_fvwmclnt"):].strip()
        if len(inner) >= 2 and inner[0] in "\"'" and inner[-1] == inner[0]:
            inner = inner[1:-1]
        if not inner.startswith("Exec exec "):
            return None  # FVWM module/function, not portable
        inner = inner[len("Exec exec "):]
    else:
        inner = raw
    for key, value in INFOSTORE_ENV.items():
        inner = inner.replace("$[infostore.%s]" % key, value)
    if "$[" in inner or inner.startswith("f_") or inner.startswith("SendToModule"):
        return None
    try:
        return shlex.split(inner)
    except ValueError:
        return None


def parse_subpanels():
    """Parse Subpanels.actions into [(panel_name, [(label, cmd), ...])]."""
    paths = [
        os.path.join(HOME, ".NsCDE", "Subpanels.actions"),
        os.path.join(WAYLAND_DATADIR, "defaults", "Subpanels.actions"),
        "@DATADIR@/defaults/Subpanels.actions",
    ]
    path = next((p for p in paths if os.path.exists(p)), None)
    if path is None:
        return []
    panels = {}
    order = []
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split(",")
            if len(parts) < 2:
                continue
            pid, key = parts[0], parts[1]
            if pid not in panels:
                panels[pid] = {"name": pid, "enabled": False, "entries": []}
                order.append(pid)
            if key == "NAME" and len(parts) > 2:
                panels[pid]["name"] = clean_label(parts[2])
            elif key == "ENABLED" and len(parts) > 2:
                panels[pid]["enabled"] = parts[2].strip() == "1"
            elif key == "ENTRY" and len(parts) >= 6:
                label = clean_label(parts[2])
                cmd = wayland_cmd(",".join(parts[5:]))
                if cmd is not None:
                    panels[pid]["entries"].append((label, cmd))
    result = []
    for pid in order:
        panel = panels[pid]
        if panel["enabled"] and panel["entries"]:
            result.append((panel["name"], panel["entries"]))
    return result


class SubpanelMenu:
    """CDE subpanels as a GTK menu: one submenu per enabled subpanel."""

    def __init__(self):
        self.menu = Gtk.Menu()
        for name, entries in parse_subpanels():
            submenu = Gtk.Menu()
            for label, cmd in entries:
                item = Gtk.MenuItem(label=label)
                item.connect("activate", self.run, cmd)
                submenu.append(item)
            top = Gtk.MenuItem(label=name)
            top.set_submenu(submenu)
            self.menu.append(top)
        self.menu.show_all()

    def run(self, item, cmd):
        try:
            subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        except OSError as err:
            print("nscde_paneld: cannot run %s: %s" % (cmd, err),
                  file=sys.stderr)

    def popup(self, widget):
        self.menu.popup_at_widget(
            widget, Gdk.Gravity.NORTH_WEST,
            Gdk.Gravity.SOUTH_WEST, None
        )


def read_desktop_names():
    """Read desktop names from the labwc rc.xml (user copy first)."""
    paths = [
        os.path.join(HOME, ".NsCDE", "wayland", "labwc", "rc.xml"),
        os.path.join(WAYLAND_DATADIR, "labwc", "rc.xml"),
    ]
    for path in paths:
        if not os.path.exists(path):
            continue
        try:
            root = ET.parse(path).getroot()
        except ET.ParseError:
            continue
        names_node = root.find("core/desktops/names")
        if names_node is None:
            continue
        names = [n.text.strip() for n in names_node.findall("name")
                 if n.text and n.text.strip()]
        if names:
            return names
    return ["One", "Two", "Three", "Four"]


# CDE WSM button colours (data/fvwm/Colorset.fvwmconf 40/42/44/46):
# each workspace has a fixed base colour; the current one is sunken
# (hi/sh swapped), the others raised. Text is always white.
WSM_COLORS = [
    ((0x89, 0x98, 0xaa), (0xcb, 0xb8, 0xd2), (0x47, 0x4e, 0x58)),  # One
    ((0xc6, 0xb2, 0xa8), (0xe7, 0xde, 0xda), (0x6b, 0x61, 0x60)),  # Two
    ((0x49, 0x92, 0xa7), (0xad, 0xce, 0xd7), (0x24, 0x49, 0x53)),  # Three
    ((0xb7, 0x87, 0x8d), (0xdf, 0xca, 0xcd), (0x5e, 0x46, 0x49)),  # Four
]
WSM_SURFACE = (0xc6, 0xb2, 0xa8)   # Colorset 23 (WSM background)
WSM_TEXT = (0xff, 0xff, 0xff)


SECTION_CSS = b"""
.nscde-section {
  border-style: solid;
  border-width: 2px;
  border-color: #4f4f50 #d2d2d3 #d2d2d3 #4f4f50;
  padding: 2px;
  background-color: #999999;
}
"""


def install_section_css():
    provider = Gtk.CssProvider()
    provider.load_from_data(SECTION_CSS)
    Gtk.StyleContext.add_provider_for_screen(
        Gdk.Screen.get_default(), provider,
        Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION,
    )


class PanelSection(Gtk.Box):
    """A CDE FrontPanel section: sunken frame around a group of widgets."""

    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.HORIZONTAL, spacing=2)
        self.get_style_context().add_class("nscde-section")


class WorkspaceButton(Gtk.DrawingArea):
    """CDE WSM workspace button (FvwmScript WSM-4, widgets 1-4).

    Base colour per workspace, raised when inactive and sunken for the
    current workspace, white text (pixelsize 14), 126x30 like the
    original.
    """

    WIDTH = 126
    HEIGHT = 30

    def __init__(self, label, index, on_click):
        super().__init__()
        self.label = label
        self.index = index
        self.on_click = on_click
        self.bg, self.hi, self.sh = WSM_COLORS[index % len(WSM_COLORS)]
        self.active = False
        self.pressed = False
        self.set_size_request(self.WIDTH, self.HEIGHT)
        self.set_can_focus(False)
        self.add_events(
            Gdk.EventMask.BUTTON_PRESS_MASK
            | Gdk.EventMask.BUTTON_RELEASE_MASK
        )
        self.connect("draw", self.on_draw)
        self.connect("button-press-event", self.on_press)
        self.connect("button-release-event", self.on_release)

    def on_draw(self, widget, cr):
        w = widget.get_allocated_width()
        h = widget.get_allocated_height()
        cr.set_source_rgb(*rgb(self.bg))
        cr.rectangle(0, 0, w, h)
        cr.fill()

        if self.active:
            top_left, bottom_right = self.sh, self.hi   # sunken
        else:
            top_left, bottom_right = self.hi, self.sh   # raised
        cr.set_source_rgb(*rgb(top_left))
        cr.rectangle(0, 0, w, BEVEL)
        cr.fill()
        cr.rectangle(0, 0, BEVEL, h)
        cr.fill()
        cr.set_source_rgb(*rgb(bottom_right))
        cr.rectangle(0, h - BEVEL, w, BEVEL)
        cr.fill()
        cr.rectangle(w - BEVEL, 0, BEVEL, h)
        cr.fill()

        cr.set_source_rgb(*rgb(WSM_TEXT))
        cr.select_font_face("sans", 0, 0)
        cr.set_font_size(14)
        ext = cr.text_extents(self.label)
        cr.move_to((w - ext.width) / 2, h / 2 + ext.height / 2 - 1)
        cr.show_text(self.label)
        return False

    def on_press(self, widget, event):
        if event.button == 1:
            self.pressed = True
            return True
        return False

    def on_release(self, widget, event):
        if event.button == 1 and self.pressed:
            self.pressed = False
            self.on_click(self.index)
            return True
        return False


class PanelMenuButton(Gtk.DrawingArea):
    """19x14 menu button at the top of the FrontPanel left edge."""

    WIDTH = 19
    HEIGHT = 14

    def __init__(self, on_click):
        super().__init__()
        self.on_click = on_click
        self.pressed = False
        self.set_size_request(self.WIDTH, self.HEIGHT)
        self.set_can_focus(False)
        self.add_events(
            Gdk.EventMask.BUTTON_PRESS_MASK
            | Gdk.EventMask.BUTTON_RELEASE_MASK
        )
        self.connect("draw", self.on_draw)
        self.connect("button-press-event", self.on_press)
        self.connect("button-release-event", self.on_release)
        self.icon = None
        path = os.path.join(ICON_DIR, "FpMenu.png")
        if os.path.exists(path):
            self.icon = GdkPixbuf.Pixbuf.new_from_file(path)

    def on_draw(self, widget, cr):
        w = widget.get_allocated_width()
        h = widget.get_allocated_height()
        draw_bevel(cr, w, h, self.pressed)
        if self.icon is not None:
            cr.save()
            cr.translate((w - self.icon.get_width()) / 2,
                         (h - self.icon.get_height()) / 2)
            Gdk.cairo_set_source_pixbuf(cr, self.icon, 0, 0)
            cr.paint()
            cr.restore()
        return False

    def on_press(self, widget, event):
        if event.button == 1:
            self.pressed = True
            self.queue_draw()
            return True
        return False

    def on_release(self, widget, event):
        if event.button == 1 and self.pressed:
            self.pressed = False
            self.queue_draw()
            self.on_click()
            return True
        return False


class PanelHandle(Gtk.DrawingArea):
    """19x63 CDE panel handle (FpHandle.xpm) under the menu button."""

    WIDTH = 19
    HEIGHT = 63

    def __init__(self):
        super().__init__()
        self.set_size_request(self.WIDTH, self.HEIGHT)
        self.connect("draw", self.on_draw)
        self.icon = None
        path = os.path.join(ICON_DIR, "FpHandle.png")
        if os.path.exists(path):
            self.icon = GdkPixbuf.Pixbuf.new_from_file_at_scale(
                path, self.WIDTH, self.HEIGHT, True)

    def on_draw(self, widget, cr):
        w = widget.get_allocated_width()
        h = widget.get_allocated_height()
        cr.set_source_rgb(*rgb(COL_SURFACE))
        cr.rectangle(0, 0, w, h)
        cr.fill()
        if self.icon is not None:
            cr.save()
            cr.translate((w - self.icon.get_width()) / 2,
                         (h - self.icon.get_height()) / 2)
            Gdk.cairo_set_source_pixbuf(cr, self.icon, 0, 0)
            cr.paint()
            cr.restore()
        return False


class WorkspaceGrid(Gtk.Grid):
    """CDE WSM workspace buttons in the classic 2x2 matrix.

    labwc 0.20 has no IPC and its ext-workspace implementation exposes a
    single workspace only (verified), so the current desktop is tracked
    optimistically: clicking a button switches via the GoToDesktop
    keybinding (wtype) and updates the highlight locally.
    """

    def __init__(self, names):
        super().__init__()
        self.set_column_spacing(6)
        self.set_row_spacing(5)
        self.override_background_color(
            Gtk.StateFlags.NORMAL, Gdk.RGBA(*rgb(WSM_SURFACE), 1.0)
        )
        self.current = 0
        self.buttons = []
        for i, name in enumerate(names):
            btn = WorkspaceButton(name, i, self.switch_to)
            self.attach(btn, i % 2, i // 2, 1, 1)
            self.buttons.append(btn)
        self.set_current(0)

    def switch_to(self, index):
        self.set_current(index)
        try:
            subprocess.Popen(
                ["wtype", "-M", "logo", "-k", str(index + 1)],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
        except OSError as err:
            print("nscde_paneld: cannot switch desktop: %s" % err,
                  file=sys.stderr)

    def set_current(self, index):
        self.current = index
        for i, btn in enumerate(self.buttons):
            btn.active = i == index
            btn.queue_draw()


class MailApplet(Gtk.DrawingArea):
    """CDE CheckMail applet: mail tray icon with unread counter."""

    SIZE = 56
    ICON = 44

    def __init__(self):
        super().__init__()
        self.pressed = False
        self.count = 0
        self.set_size_request(self.SIZE, self.SIZE)
        self.set_can_focus(False)
        self.add_events(
            Gdk.EventMask.BUTTON_PRESS_MASK
            | Gdk.EventMask.BUTTON_RELEASE_MASK
        )
        self.connect("draw", self.on_draw)
        self.connect("button-press-event", self.on_press)
        self.connect("button-release-event", self.on_release)
        self.mail_icon = self._load("DtMail")
        self.new_icon = self._load("NewMail")
        GLib.timeout_add_seconds(60, self.check_mail)
        # check_mail returns True for the timeout source; wrap it so the
        # one-shot idle source does not repeat forever.
        GLib.idle_add(lambda: (self.check_mail(), False)[1])

    @staticmethod
    def _load(name):
        path = os.path.join(ICON_DIR, name + ".png")
        if os.path.exists(path):
            return GdkPixbuf.Pixbuf.new_from_file_at_scale(
                path, MailApplet.ICON, MailApplet.ICON, True)
        return None

    @staticmethod
    def _maildirs():
        dirs = []
        for base in (os.path.join(HOME, "Maildir"),
                     os.path.join(HOME, ".local", "share", "mail")):
            if not os.path.isdir(base):
                continue
            if os.path.basename(base) == "Maildir":
                newdir = os.path.join(base, "new")
                if os.path.isdir(newdir):
                    dirs.append(newdir)
                continue
            try:
                names = os.listdir(base)
            except OSError:
                continue
            for name in names:
                for sub in ("new", "INBOX/new", "Inbox/new"):
                    path = os.path.join(base, name, sub)
                    if os.path.isdir(path):
                        dirs.append(path)
        return dirs

    def check_mail(self):
        total = 0
        for directory in self._maildirs():
            try:
                total += len(os.listdir(directory))
            except OSError:
                pass
        if total != self.count:
            self.count = total
            self.queue_draw()
        return True

    def on_draw(self, widget, cr):
        w = widget.get_allocated_width()
        h = widget.get_allocated_height()
        draw_bevel(cr, w, h, self.pressed)
        icon = self.new_icon if self.count > 0 else self.mail_icon
        if icon is not None:
            cr.save()
            cr.translate((w - icon.get_width()) / 2,
                         (h - icon.get_height()) / 2)
            Gdk.cairo_set_source_pixbuf(cr, icon, 0, 0)
            cr.paint()
            cr.restore()
        if self.count > 0:
            badge = str(min(self.count, 99))
            cr.set_source_rgb(*rgb((0xc0, 0x00, 0x00)))
            cr.arc(w - 10, 10, 8, 0, 2 * math.pi)
            cr.fill()
            cr.set_source_rgb(1, 1, 1)
            cr.select_font_face("sans", 0, 0)
            cr.set_font_size(10)
            ext = cr.text_extents(badge)
            cr.move_to(w - 10 - ext.width / 2, 10 + ext.height / 2)
            cr.show_text(badge)
        return False

    def on_press(self, widget, event):
        if event.button == 1:
            self.pressed = True
            self.queue_draw()
            return True
        return False

    def on_release(self, widget, event):
        if event.button == 1 and self.pressed:
            self.pressed = False
            self.queue_draw()
            for cmd in (["thunderbird"], ["xdg-open", "mailto:"]):
                try:
                    subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                                     stderr=subprocess.DEVNULL)
                    break
                except OSError:
                    continue
            return True
        return False


class TrayIconButton(Gtk.DrawingArea):
    """Small Motif button showing one StatusNotifierItem icon."""

    SIZE = 40
    ICON = 24

    def __init__(self, item):
        super().__init__()
        self.item = item
        self.pressed = False
        self.set_size_request(self.SIZE, self.SIZE)
        self.set_can_focus(False)
        self.add_events(
            Gdk.EventMask.BUTTON_PRESS_MASK
            | Gdk.EventMask.BUTTON_RELEASE_MASK
        )
        self.connect("draw", self.on_draw)
        self.connect("button-press-event", self.on_press)
        self.connect("button-release-event", self.on_release)

    def on_draw(self, widget, cr):
        w = widget.get_allocated_width()
        h = widget.get_allocated_height()
        draw_bevel(cr, w, h, self.pressed)
        pixbuf = self.item.pixbuf
        if pixbuf is not None:
            cr.save()
            cr.translate((w - pixbuf.get_width()) / 2,
                         (h - pixbuf.get_height()) / 2)
            Gdk.cairo_set_source_pixbuf(cr, pixbuf, 0, 0)
            cr.paint()
            cr.restore()
        return False

    def on_press(self, widget, event):
        self.pressed = True
        self.queue_draw()
        return True

    def on_release(self, widget, event):
        self.pressed = False
        self.queue_draw()
        if event.button == 1:
            self.item.activate()
        elif event.button == 2:
            self.item.secondary_activate()
        elif event.button == 3:
            self.item.context_menu()
        return True


class TrayBox(Gtk.Box):
    """SNI tray: hosts org.kde.StatusNotifierWatcher and shows item icons."""

    def __init__(self):
        super().__init__(orientation=Gtk.Orientation.HORIZONTAL, spacing=1)
        self._widgets = []
        self.host = tray.TrayHost(self.rebuild)

    def rebuild(self):
        for widget in self._widgets:
            self.remove(widget)
            widget.destroy()
        self._widgets = []
        for item in self.host.items:
            btn = TrayIconButton(item)
            self.pack_start(btn, False, False, 0)
            self._widgets.append(btn)
        self.show_all()


class Panel(Gtk.Window):
    def __init__(self):
        super().__init__(type=Gtk.WindowType.TOPLEVEL)
        self.set_decorated(False)
        self.set_resizable(False)

        GtkLayerShell.init_for_window(self)
        GtkLayerShell.set_layer(self, GtkLayerShell.Layer.TOP)
        for edge in (
            GtkLayerShell.Edge.BOTTOM,
            GtkLayerShell.Edge.LEFT,
            GtkLayerShell.Edge.RIGHT,
        ):
            GtkLayerShell.set_anchor(self, edge, True)
        GtkLayerShell.set_exclusive_zone(self, PANEL_HEIGHT)

        install_section_css()
        names = read_desktop_names()

        box = Gtk.Box(orientation=Gtk.Orientation.HORIZONTAL, spacing=4)
        box.override_background_color(
            Gtk.StateFlags.NORMAL, Gdk.RGBA(*rgb(COL_SURFACE), 1.0)
        )

        # CDE left edge: menu button on top of the handle
        left_col = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=1)
        left_col.pack_start(
            PanelMenuButton(lambda: subprocess.Popen(
                ["wtype", "-M", "logo", "-k", "space"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)),
            False, False, 0)
        left_col.pack_start(PanelHandle(), False, False, 0)
        box.pack_start(left_col, False, False, 0)

        # CDE section 1: clock, calendar, mail, terminal, printer
        sec_a = PanelSection()
        sec_a.pack_start(AnalogClock(), False, False, 1)
        sec_a.pack_start(MonthDayField(), False, False, 1)
        sec_a.pack_start(MailApplet(), False, False, 1)
        sec_a.pack_start(MotifButton("Fpterm", ["xterm"]), False, False, 1)
        sec_a.pack_start(
            MotifButton("Fpprnt",
                        ["xdg-open", os.path.join(HOME, "Documents")]),
            False, False, 1)
        box.pack_start(sec_a, False, False, 0)

        # CDE section 2: 2x2 workspace matrix + exit
        sec_b = PanelSection()
        sec_b.pack_start(WorkspaceGrid(names), False, False, 1)
        sec_b.pack_start(MotifButton("Fpexit", ["labwc", "--exit"]),
                         False, False, 1)
        box.pack_start(sec_b, False, False, 0)

        # CDE section 3: applications and utilities
        self.subpanels = SubpanelMenu()
        sec_c = PanelSection()
        sec_c.pack_start(
            MotifButton("Fpmenu", ["wtype", "-M", "logo", "-k", "space"]),
            False, False, 1)
        sec_c.pack_start(MotifButton("Fpapps", ["wofi", "--show", "drun"]),
                         False, False, 1)
        sec_c.pack_start(MotifButton("Fphome", ["xdg-open", HOME]),
                         False, False, 1)
        sec_c.pack_start(
            MotifButton("Fpstyle", [sys.executable,
                                    os.path.join(os.path.dirname(
                                        os.path.abspath(__file__)),
                                        "stylemgr.py")]),
            False, False, 1)
        sec_c.pack_start(
            MotifButton("Multimedia",
                        on_click=lambda w: self.subpanels.popup(w)),
            False, False, 1)
        sec_c.pack_start(
            MotifButton("Fphelp",
                        ["xdg-open", "/usr/local/share/doc/nscde"]),
            False, False, 1)
        sec_c.pack_start(MotifButton("Fplock", ["swaylock", "-f"]),
                         False, False, 1)
        box.pack_start(sec_c, False, False, 0)

        box.pack_start(Gtk.Box(), True, True, 0)
        box.pack_start(TrayBox(), False, False, 2)

        self.add(box)
        self.set_size_request(0, PANEL_HEIGHT)
        self.connect("destroy", Gtk.main_quit)


def main():
    pid_file = os.path.join(HOME, ".NsCDE", "wayland", "paneld.pid")
    try:
        os.makedirs(os.path.dirname(pid_file), exist_ok=True)
        with open(pid_file, "w", encoding="utf-8") as handle:
            handle.write(str(os.getpid()))
    except OSError:
        pass

    def reload_theme(signum, frame):
        # Re-exec so theme.json is picked up from scratch.
        os.execv(sys.executable, [sys.executable] + sys.argv)

    signal.signal(signal.SIGHUP, reload_theme)

    panel = Panel()
    panel.show_all()
    Gtk.main()


if __name__ == "__main__":
    main()
