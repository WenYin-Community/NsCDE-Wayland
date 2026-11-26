# NsCDE on Wayland (labwc)

> **Historical document.** This README describes the retired
> Python/PyGTK panel port (nscde_paneld, sfwbar fallback, nscde-theme).
> That code has been removed from the repository. The current direction
> is the FvwmScript compatibility layer (fvwm-compatd + libfvwmscript)
> — see the top-level `README.md` and `AGENTS.md`. The labwc protocol
> findings below (troubleshooting section) remain valid.

Wayland session for NsCDE, built around the **labwc** stacking compositor.
It reimplements the CDE look and feel natively: Motif window decorations,
the FrontPanel (self-drawn `nscde_paneld`), the workspace switcher, the
CDE menus and the `.dp` palette theme chain.

The X11/FVWM session in this repository is completely untouched; both
sessions can coexist.

## Components

| Component | Path | Purpose |
|---|---|---|
| `nscde-wayland` | `wayland/bin/` | Session launcher (environment, keyring, IME), execs `labwc -C <conf>` |
| `rc.xml` / `menu.xml` | `wayland/labwc/` | Window rules, keybindings, root menu (TRANSLATED from `Menus.fvwmconf`) |
| `autostart` | `wayland/labwc/` | Starts swaybg, `nscde_paneld`, swayidle, dunst |
| theme | `wayland/theme/NsCDE/openbox-3/themerc.in` | CDE decorations (Broica palette) |
| `nscde_paneld` | `lib/python/nscde_wayland/panel.py` | Self-drawn FrontPanel: Motif 3D buttons, pclock analog clock, MonthDay, Mail applet, WSM workspace buttons, subpanels, SNI tray |
| `tray.py` | `lib/python/nscde_wayland/` | StatusNotifierWatcher + host implementation |
| `nscde-app-menu` | `wayland/bin/` | Applications pipemenu (wraps `labwc-menu-generator`, filters X11-only entries) |
| `nscde-theme` | `wayland/bin/` | `.dp` palette → themerc + panel colours + backdrop colour |
| `nscde-exit` | `wayland/bin/` | CDE-style session exit dialog (wofi) |
| `nscde-colorpicker` | `wayland/bin/` | CDE colorpicker equivalent (slurp + grim + wl-copy) |
| `swaylock.conf` | `wayland/` | CDE lock screen theme |
| `sfwbar` config | `wayland/sfwbar/` | Fallback panel (used only if `nscde_paneld` is absent) |

## Dependencies

Fedora 45 package names:

```
labwc swaybg swaylock swayidle wofi wlrctl wtype python3-pywayland
python3-gobject gtk3 gtk-layer-shell dunst grim slurp wl-clipboard
```

`sfwbar` is optional (fallback panel).

## Installation

```sh
./autogen.sh
./configure --prefix=/usr/local
make
sudo make install
```

This installs:

- `/usr/local/bin/nscde-wayland` (and the helper scripts)
- `/usr/local/share/NsCDE/wayland/` (labwc config, sfwbar config, icons)
- `/usr/local/share/themes/NsCDE/openbox-3/themerc` (default theme)
- `/usr/local/lib/NsCDE/python/nscde_wayland/` (panel + tray)
- `/usr/share/wayland-sessions/nscde-wayland.desktop` (login entry)

Then pick **NsCDE (Wayland)** in the display manager.

## Themes

```sh
nscde-theme -l                 # list palettes
nscde-theme -p Broica          # generate + reload (labwc/paneld/swaybg)
nscde-theme -p BlueNight
```

The generated files are:

- `~/.local/share/themes/NsCDE/openbox-3/themerc` (window decorations)
- `~/.NsCDE/wayland/theme.json` (panel colours)
- `~/.NsCDE/wayland/backdrop.color` (wallpaper base colour)

GTK application theming keeps using the existing `themegen` pipeline
from the X11 session.

## Known limitations

- **Workspace state is optimistic**: labwc 0.20 has no IPC and its
  ext-workspace implementation exposes a single workspace; the Xwayland
  root window has no EWMH desktop properties. The WSM buttons switch
  desktops via the keyboard binding (`wtype`) and update the highlight
  locally. Switching desktops by keyboard or mouse wheel does not update
  the highlight, and per-desktop wallpaper switching is not available.
- Window borders use solid/gradient textures; the Motif 3D bevel is
  approximated (the panel buttons are drawn with full Motif bevelling).
- The titlebar button layout is fixed by labwc to `menu:iconify,max`
  (no close button, matching CDE).
- The SNI tray needs to own `org.kde.StatusNotifierWatcher`; in a session
  where another tray host (e.g. plasmashell) already owns it, the panel
  falls back to X11-session behaviour (no tray).

## Acceptance checklist (real display-manager session)

Run `nscde-verify` first (32 checks), then verify interactively:

| # | Action | Expected |
|---|---|---|
| 1 | Right-click on the desktop | CDE root menu (`#93abbf` body) |
| 2 | `Win+Space` or Menu key | Same root menu |
| 3 | `Ctrl+Left` / `Ctrl+Right` | Switch between desktops One..Four |
| 4 | Inspect the bottom panel | pclock ticking, MonthDay, mail icon, 10 CDE buttons, WSM bar (One highlighted), tray |
| 5 | Click the palette button (Fpstyle) | Style Manager opens; choose BlueNight → decorations, panel, wallpaper and dunst recolour; choose Broica to restore |
| 6 | `Win+F12` / `Ctrl+Esc` | Terminal / window list (wofi) |
| 7 | `Print`, drag a region | Screenshot copied to clipboard |
| 8 | `Win+Alt+L` | CDE-coloured lock screen; unlock with password |
| 9 | Menu "Exit NsCDE" | wofi confirmation dialog |
| 10 | Log back into the original session | X11 session fully usable (config files untouched) |

Troubleshooting:

- labwc session logs: `journalctl --user -b | grep -i labwc`
- panel manually: `WAYLAND_DISPLAY=$WAYLAND_DISPLAY python3 /usr/local/lib/NsCDE/python/nscde_wayland/panel.py`
- theme regeneration: `nscde-theme -p Broica` (add `--no-reload` to skip reloads)
- `nscde-verify` prints the failing item with its path

## Reverting

Everything Wayland-specific lives under `wayland/` and
`lib/python/nscde_wayland/`. Removing these directories and the installed
copies restores the original X11-only layout; the X11 session is
unaffected.
