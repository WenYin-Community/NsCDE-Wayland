project('nscde-compat', 'c',
  version : '0.1.0',
  license : 'GPL-3.0-or-later',
  default_options : [
    'c_std=c11',
    'warning_level=2',
    'buildtype=debugoptimized',
  ])

wayland_dep = dependency('wayland-client')
wayland_protos = dependency('wayland-protocols', version : '>= 1.34')
wpp_pkgdatadir = wayland_protos.get_variable(pkgconfig : 'pkgdatadir')

scanner = find_program('wayland-scanner')

gen_wayland_header = generator(scanner,
  output : '@BASENAME@-client-protocol.h',
  arguments : ['client-header', '@INPUT@', '@OUTPUT@'])

gen_wayland_code = generator(scanner,
  output : '@BASENAME@-protocol.c',
  arguments : ['private-code', '@INPUT@', '@OUTPUT@'])

xdg_shell_xml = join_paths(wpp_pkgdatadir, 'stable', 'xdg-shell', 'xdg-shell.xml')
ext_workspace_xml = join_paths(wpp_pkgdatadir, 'staging', 'ext-workspace',
  'ext-workspace-v1.xml')

# Shared module-protocol primitives (fvwm3 wire format).
subdir('proto')

# Vendored fvwm3 FvwmScript parser (Phase 2).
subdir('parser')

# PoC ext-workspace probe and, later, event-bridge helpers.
subdir('tools')

# The FvwmScript-compatible Wayland frontend and its shared runtime.
subdir('libfvwmscript')

# Vendored FvwmButtons layout engine (Phase 6: original panel).
subdir('fvwmbuttons')

# FrontPanel host (Phase 3, C1 in-process applet embedding).
subdir('panel')

# The session daemon replacing FVWM's service surface.
subdir('compatd')
