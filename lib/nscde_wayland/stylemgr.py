#!/usr/bin/env python3

#
# This file is a part of the NsCDE - Not so Common Desktop Environment
# Licence: GPLv3
#

"""NsCDE Color Style Manager (Wayland edition).

Self-drawn CDE-style palette chooser: lists the available .dp palettes as
colour swatch cards and applies the selection through nscde-theme
(which updates themerc, paneld, swaybg and dunst).
"""

import os
import subprocess
import sys

import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")

from gi.repository import Gdk, Gtk

WAYLAND_DATADIR = os.environ.get(
    "NSCDE_WAYLAND_DATADIR", "/usr/local/share/nscde-wayland"
)
HOME = os.path.expanduser("~")

PALETTE_DIRS = (
    os.path.join(HOME, ".NsCDE", "palettes"),
    os.path.join(WAYLAND_DATADIR, "palettes"),
    "@DATADIR@/palettes",
)

COL_SURFACE = (0x99, 0x99, 0x99)
COL_HI = (0xd2, 0xd2, 0xd3)
COL_SH = (0x4f, 0x4f, 0x50)
COL_FG = (0x00, 0x00, 0x00)
BEVEL = 2
CARD_W = 132
CARD_H = 96
SWATCH = 12


def rgb(color):
    return tuple(c / 255.0 for c in color)


def list_palettes():
    seen = {}
    for base in PALETTE_DIRS:
        if not os.path.isdir(base):
            continue
        for name in sorted(os.listdir(base)):
            if name.endswith(".dp") and name not in seen:
                seen[name] = os.path.join(base, name)
    return sorted(seen.items())


def load_palette(path):
    colors = []
    try:
        with open(path, encoding="utf-8") as handle:
            for line in handle:
                line = line.strip()
                if line.startswith("#") and len(line) >= 13:
                    # .dp colours are 16-bit per channel: #rrrrggggbbbb
                    colors.append((
                        int(line[1:3], 16),
                        int(line[5:7], 16),
                        int(line[9:11], 16),
                    ))
    except (OSError, ValueError):
        return []
    return colors


class PaletteCard(Gtk.DrawingArea):
    """One palette: 8-colour swatch grid plus the palette name."""

    def __init__(self, name, colors, active, on_click):
        super().__init__()
        self.name = name
        self.colors = colors
        self.active = active
        self.on_click = on_click
        self.pressed = False
        self.set_size_request(CARD_W, CARD_H)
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
        cr.set_source_rgb(*rgb(COL_SURFACE))
        cr.rectangle(0, 0, w, h)
        cr.fill()
        # bevel (pressed look for the active palette)
        top, left = (COL_SH, COL_SH) if self.pressed else (COL_HI, COL_HI)
        bottom, right = (COL_HI, COL_HI) if self.pressed else (COL_SH, COL_SH)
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

        # swatches: 4 columns x 2 rows
        margin = 8
        cols = 4
        cell_w = (w - 2 * margin - (cols - 1) * 4) / cols
        for i, color in enumerate(self.colors[:8]):
            col = i % cols
            row = i // cols
            x = margin + col * (cell_w + 4)
            y = margin + row * (cell_w + 4)
            cr.set_source_rgb(*rgb(color))
            cr.rectangle(x, y, cell_w, cell_w)
            cr.fill()
            cr.set_source_rgb(*rgb(COL_SH))
            cr.rectangle(x, y + cell_w, cell_w, 1)
            cr.fill()
            cr.rectangle(x + cell_w, y, 1, cell_w)
            cr.fill()

        # name
        cr.set_source_rgb(*rgb(COL_FG))
        cr.select_font_face("sans", 0, 0)
        cr.set_font_size(11)
        ext = cr.text_extents(self.name)
        cr.move_to((w - ext.width) / 2, h - 10)
        cr.show_text(self.name)

        if self.active:
            cr.set_source_rgb(*rgb((0xed, 0xa8, 0x70)))
            cr.set_line_width(3)
            cr.rectangle(2, 2, w - 4, h - 4)
            cr.stroke()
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
            self.on_click(self.name)
            return True
        return False


def current_palette():
    path = os.path.join(HOME, ".NsCDE", "wayland", "theme.json")
    try:
        import json
        with open(path, encoding="utf-8") as handle:
            data = json.load(handle)
        if isinstance(data, dict):
            return data.get("name", "Broica")
    except (OSError, ValueError):
        pass
    return "Broica"


class StyleManager(Gtk.Window):
    def __init__(self):
        super().__init__(title="Color Style Manager")
        self.set_border_width(8)
        self.set_resizable(True)
        self.active = current_palette()
        self.cards = {}

        grid = Gtk.Grid()
        grid.set_row_spacing(6)
        grid.set_column_spacing(6)
        palettes = list_palettes()
        for i, (filename, path) in enumerate(palettes):
            name = filename[:-3]
            colors = load_palette(path)
            card = PaletteCard(name, colors, name == self.active,
                               self.apply_palette)
            grid.attach(card, i % 4, i // 4, 1, 1)
            self.cards[name] = card

        scroll = Gtk.ScrolledWindow()
        scroll.set_policy(Gtk.PolicyType.NEVER, Gtk.PolicyType.AUTOMATIC)
        scroll.set_min_content_height(min(4 * (CARD_H + 6), 420))
        scroll.add(grid)

        close = Gtk.Button(label="Close")
        close.connect("clicked", lambda *_: Gtk.main_quit())

        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8)
        box.pack_start(scroll, True, True, 0)
        box.pack_end(close, False, False, 0)
        self.add(box)
        self.connect("destroy", Gtk.main_quit)

    def apply_palette(self, name):
        if name == self.active:
            return
        try:
            subprocess.Popen(["nscde-theme", "-p", name],
                             stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        except OSError as err:
            print("stylemgr: cannot run nscde-theme: %s" % err,
                  file=sys.stderr)
            return
        self.active = name
        for card_name, card in self.cards.items():
            card.active = card_name == name
            card.queue_draw()


def main():
    manager = StyleManager()
    manager.show_all()
    Gtk.main()


if __name__ == "__main__":
    main()
