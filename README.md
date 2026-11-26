# NsCDE-Wayland

A standalone NsCDE (Not so Common Desktop Environment) session for
Wayland, built around the **labwc** stacking compositor. This project was
split out of the [NsCDE](https://github.com/NsCDE/NsCDE) X11/FVWM tree so
the two sessions can evolve independently.

## Goal

Run the original NsCDE FvwmScript ecosystem **unmodified** on a Wayland
compositor:

- all 39 FvwmScript scripts (26,724 lines) from the NsCDE tree run
  without changes — Style Manager, WSM workspace switcher, applets,
  dialogs;
- **Wayland-native only**: no Xwayland, no X11 client code;
- **labwc stays stock** (no fork): the compatibility layer only uses
  public protocols (wlr-foreign-toplevel, ext-workspace-v1,
  layer-shell) and signals.

## Architecture (planned)

```
login manager → nscde-wayland (bash) → labwc -C <conf>
                                          │
        fvwm-compatd ────────────────────┤ session daemon
        · forks FvwmScript modules with the classic    │
          argv pipe-fd handshake (fvwm3 protocol)      │
        · synthesizes M_CONFIG_INFO (ImagePath,        │
          Colorsets, *FvwmScript* lines)               │
        · interprets the FVWM command subset used by   │
          the scripts (Exec/Module/Read/InfoStore…)    │
        · bridges foreign-toplevel/ext-workspace       │
          events into module packets (M_MAP, …)        │
        · hosts the FrontPanel (FrontPanel.actions /   │
          Subpanels.actions)                           │
                 │
        libfvwmscript (C, ported from fvwm3)
        · script.y / scanner.l / Instructions.c kept as-is
        · X11 window layer rewritten: wayland-client +
          xdg-shell (dialogs) — dialogs run as separate
          processes speaking the real module protocol
        · applets (MonthDay, CheckMail, WSM, FpLite) load
          in-process into the panel host and render as
          wl_subsurfaces — the only Wayland equivalent
          of FvwmButtons Swallow
        · rendering: cairo + Pango; XPM/PNG icons via
          gdk-pixbuf
```

The Python/PyGTK panel that used to live in `lib/nscde_wayland/` has
been removed; that approach is superseded by this port.

## Current state

Working today: session launcher, labwc configuration (CDE decorations,
menus, keybindings), static Broica themerc, swaylock theme, autostart
(wallpaper/notifications/idle-lock), helper scripts.

**The compatibility layer is not implemented yet** — this repository
currently provides the session scaffolding it will plug into.

## Repository layout

| Path | Purpose |
|---|---|
| `wayland/bin/` | `nscde-wayland` launcher, app-menu pipemenu filter, exit dialog, colorpicker, verifier |
| `wayland/labwc/` | `rc.xml` / `menu.xml` / `autostart` / `environment` templates |
| `wayland/theme/` | Openbox-style themerc (Broica) |
| `wayland/icons/`, `wayland/backdrops/` | runtime PNG resources |
| `icons-src/`, `backdrops-src/` | original CDE XPM sources (168 backdrops) |
| `palettes/` | all 82 NsCDE `.dp` palettes |
| `defaults/` | `FrontPanel.actions`, `Subpanels.actions`, `WSM.conf` — panel data, same format as the X11 session |

## Dependencies

Fedora package names:

```
labwc swaybg swaylock swayidle wofi wlrctl wtype grim slurp
wl-clipboard dunst python3-pillow
```

## Build and install

```sh
make                 # generate configs into build/
sudo make install    # PREFIX=/usr/local by default
```

Installs `$PREFIX/bin/nscde-wayland` + helpers, `$PREFIX/share/nscde-wayland/`
(configs, icons, palettes, defaults, backdrops), the default Openbox
theme and the display-manager session entry.

Custom prefix: `make install PREFIX=/opt/nscde-wayland`.
Staged install: `make install DESTDIR=/tmp/stage`.

Then pick **NsCDE (Wayland)** in the display manager (SDDM/GDM).

## Verification

```sh
nscde-verify        # installation self-check (files, deps, XML syntax)
```

## Known limitations

- Workspace state in labwc has no IPC; external control is limited to
  protocols and signals. The compatd design works within these limits.
- The Motif 3D bevel on window borders is approximated by labwc's
  Openbox theme (solid/gradient textures only); FvwmScript panels draw
  the full bevel themselves.
- Titlebar button layout is fixed to `menu:iconify,max` (no close
  button — matches CDE).

## Design documents

- `docs/wayland-port-plan.md` — historical implementation log of the
  earlier Python-based port (phases 0-5, findings R1-R23). The protocol
  findings (labwc `-C`, menu.xml restrictions, ext-workspace status)
  still apply; the Python panel route is retired.
