# NsCDE-Wayland

A standalone NsCDE (Not so Common Desktop Environment) session for
Wayland, built around the **labwc** stacking compositor. This project was
split out of the [NsCDE](https://github.com/NsCDE/NsCDE) X11/FVWM tree so
the two sessions can evolve independently.

It reimplements the CDE look and feel natively: Motif window decorations,
the FrontPanel (self-drawn `nscde_paneld`), the 2x2 workspace matrix, the
CDE menus and the `.dp` palette theme chain.

## Components

| Component | Path | Purpose |
|---|---|---|
| `nscde-wayland` | `wayland/bin/` | Session launcher (environment/keyring/IME), execs `labwc -C <conf>` |
| `rc.xml` / `menu.xml` | `wayland/labwc/` | Window rules, keybindings, root menu |
| `autostart` | `wayland/labwc/` | swaybg (Ankh backdrop), `nscde_paneld`, swayidle, dunst |
| theme | `wayland/theme/NsCDE/openbox-3/themerc.in` | CDE decorations (Broica palette) |
| `nscde_paneld` | `lib/nscde_wayland/panel.py` | FrontPanel: Motif 3D buttons, pclock analog clock, MonthDay/Mail applets, 2x2 WSM matrix, subpanels, SNI tray |
| `tray.py` | `lib/nscde_wayland/` | StatusNotifierWatcher + host |
| `stylemgr.py` | `lib/nscde_wayland/` | Color Style Manager (palette swatches) |
| `nscde-app-menu` | `wayland/bin/` | Applications pipemenu (filters X11-only entries) |
| `nscde-theme` | `wayland/bin/` | `.dp` palette → themerc + panel colours + backdrop + dunst |
| `nscde-exit` | `wayland/bin/` | Session exit dialog (wofi) |
| `nscde-colorpicker` | `wayland/bin/` | Colorpicker equivalent (slurp + grim + wl-copy) |
| `nscde-verify` | `wayland/bin/` | Installation self-check |
| `swaylock.conf` | `wayland/` | CDE lock screen theme |
| `sfwbar` config | `wayland/sfwbar/` | Fallback panel (used if `nscde_paneld` is absent) |

Bundled resources:

- `wayland/icons/` – FrontPanel icons converted to PNG (ready to use)
- `wayland/backdrops/` – Desk1-Ankh backdrop as PNG
- `icons-src/` – the original CDE XPM icon sources
- `backdrops-src/` – the original CDE backdrop XPM library (168 pieces)
- `palettes/` – all 82 NsCDE `.dp` palettes
- `defaults/` – `Subpanels.actions`, `WSM.conf`, `FrontPanel.actions`
  (panel data, same format as the X11 session)

## Dependencies

Fedora package names:

```
labwc swaybg swaylock swayidle wofi wlrctl wtype python3-pywayland
python3-gobject gtk3 gtk-layer-shell dunst grim slurp wl-clipboard
imagemagick (for backdrop conversion and colour handling)
```

`sfwbar` is optional (fallback panel).

## Build and install

```sh
make                 # generate configs into build/
sudo make install    # PREFIX=/usr/local by default
```

Installs:

- `$PREFIX/bin/nscde-wayland` and helper scripts
- `$PREFIX/share/nscde-wayland/` (labwc/sfwbar configs, icons, palettes,
  defaults, backdrops)
- `$PREFIX/lib/nscde-wayland/` (panel, tray, style manager, MotifColors)
- `$PREFIX/share/themes/NsCDE/openbox-3/themerc` (default theme)
- `/usr/share/wayland-sessions/nscde-wayland.desktop` (login entry)

Custom prefix: `make install PREFIX=/opt/nscde-wayland`.
Staged install: `make install DESTDIR=/tmp/stage`.

Then pick **NsCDE (Wayland)** in the display manager (SDDM/GDM).

## Themes

```sh
nscde-theme -l                 # list palettes
nscde-theme -p Broica          # generate + reload (labwc/paneld/swaybg/dunst)
nscde-theme -p BlueNight
```

Generated files:

- `~/.local/share/themes/NsCDE/openbox-3/themerc` (window decorations)
- `~/.config/nscde-wayland/theme.json` (panel colours)
- `~/.config/nscde-wayland/backdrop.color` (wallpaper fallback colour)
- `~/.config/dunst/dunstrc` (urgency colours)

The Color Style Manager (`nscde_paneld` palette button) offers the same
palettes as clickable swatch cards.

## Known limitations

- **Workspace state is optimistic**: labwc 0.20 has no IPC and its
  ext-workspace implementation exposes a single workspace; the Xwayland
  root window has no EWMH desktop properties. The 2x2 WSM buttons switch
  desktops via the keyboard binding (`wtype`) and update the highlight
  locally. Switching desktops by keyboard or mouse wheel does not update
  the highlight, and per-desktop wallpaper switching is not available.
- Window borders use solid/gradient textures; the Motif 3D bevel is
  approximated (panel buttons are drawn with full Motif bevelling).
- The titlebar button layout is fixed by labwc to `menu:iconify,max`
  (no close button, matching CDE).
- The SNI tray owns `org.kde.StatusNotifierWatcher`; if another tray host
  (e.g. plasmashell) already owns it, the panel simply shows no tray.

## Verification

```sh
nscde-verify                   # 30+ installation checks
```

Acceptance in a real session: see the checklist in the previous section
of the NsCDE project docs, or run the session and check the root menu
(right-click), WSM switching, panel applets and `nscde-theme` switching.
