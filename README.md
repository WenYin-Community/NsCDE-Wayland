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

## Architecture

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

**Phase 0-5 complete** (2026-11-27). The compatibility layer runs all 39
vendored NsCDE FvwmScript scripts unmodified on stock labwc:

- `compatd` service surface: module spawning with the fvwm3 argv-pipe
  handshake, `M_CONFIG_INFO` synthesis, FVWM command subset
  (Exec/Module/Read/PipeRead/Style/InfoStore/Schedule/Restart/…),
  script-to-script IPC (LaunchScript/SendToScript/ReceivFromScript),
  ext-workspace → `M_NEW_DESK`, wlr-foreign-toplevel window-list push;
- `fvwmscript-wl`: vendored `script.y`/`scanner.l` parser, **native
  Bloc/Instr dispatch** (control flow/Set/Do/SendSignal parameter-level;
  property commands fall back to one repr line), all widgets, xdg_popup
  PopupMenu, gettext catalogs, Init/PeriodicTasks (1 s);
- `nscde-paneld`: layer-shell FrontPanel with in-process applets
  (wl_subsurface), FrontPanel.actions (24 buttons) + Subpanels.actions
  (20 panels), entry icons and command execution, SNI watcher+host tray,
  applet click forwarding;
- `nscde-wallpaper`: per-desk background client driven by
  ext-workspace;
- session integration: autostart starts standby compatd, paneld and the
  conditional wallpaper client; `make install` installs the four compat
  binaries and the full `vendor/nscde` tree; `nscde-verify` checks them.

Validation (headless labwc, `make test-compat`, **32 acceptance scripts green**):

- 39/39 scripts start; **39/39 dispatch an interaction** (auto-click of
  the first widget with an event case, with X11 `xset` stand-ins and
  real script arguments where required);
- gate scripts ActionForm/InputForm/ExecDialog plus every Phase 1-5
  feature test (parser, IPC, popup, panel, tray, wallpaper, session).

```sh
make compat        # build the C compatibility layer (meson + ninja)
make test-compat   # full acceptance: 32 checks under headless labwc
```

## Repository layout

| Path | Purpose |
|---|---|
| `compat/` | Compatibility layer (C/meson): `compatd/`, `libfvwmscript/`, `panel/`, `proto/`, `tools/`, `parser/`, `test/` |
| `compat/vendor/fvwm3/` | Vendored FvwmScript sources + protocol libs (UPSTREAM.md) |
| `vendor/nscde/` | Vendored NsCDE data/tools: scripts, nscde_tools, fvwmconf, palettes, icons, backdrops, fontsets, po |
| `wayland/bin/` | `nscde-wayland` launcher, app-menu pipemenu filter, exit dialog, colorpicker, verifier |
| `wayland/labwc/` | `rc.xml` / `menu.xml` / `autostart` / `environment` templates |
| `wayland/theme/` | Openbox-style themerc (Broica) |
| `wayland/icons/`, `wayland/backdrops/` | runtime PNG resources |

## Dependencies

Fedora package names:

```
labwc swaybg swaylock swayidle wofi wlrctl wtype grim slurp
wl-clipboard dunst python3-pillow
# build: meson ninja gcc pkg-config wayland-devel wayland-protocols-devel
#        cairo-devel pango-devel xkbcommon-devel gdk-pixbuf2-devel
#        glib2-devel gio-2.0 dbus-devel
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
- Applets embedded in paneld cannot open xdg_popup menus (layer
  surfaces are not xdg_surfaces); module windows use real xdg_popup.
- FvwmButtons container geometry from `FrontPanel.fvwm3.fvwmconf` is not
  reproduced: paneld renders a fixed step button strip from
  `FrontPanel.actions` (documented design decision, FP-8).
- paneld owns the SNI watcher name itself; if another watcher already
  owns it, the tray degrades to a logged no-op.

## Design documents

- `docs/fvwmscript-compat-evaluation.md` — **master plan + execution
  log**: evaluation of the FvwmScript compatibility layer (source-code
  findings, labwc change tiers and the no-fork verdict,
  compatd/libfvwmscript architecture, FVWM command mapping, phased plan,
  grill review decisions Q1-Q11, Phase 0-5 results).
- `docs/phase1-*.md`, `docs/phase2-parser-plan.md`,
  `docs/phase4-frontpanel-gap-analysis.md` — per-phase gap analyses and
  implementation records.
