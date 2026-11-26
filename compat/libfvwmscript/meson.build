cairo_dep = dependency('cairo')
pango_dep = dependency('pangocairo')
gobject_dep = dependency('gobject-2.0')
gdk_pixbuf_dep = dependency('gdk-pixbuf-2.0')
xkbcommon_dep = dependency('xkbcommon')

xdg_shell_code = gen_wayland_code.process(xdg_shell_xml)
xdg_shell_header = gen_wayland_header.process(xdg_shell_xml)

fvwmscript_core_deps = [
  wayland_dep,
  cairo_dep,
  pango_dep,
  gobject_dep,
  gdk_pixbuf_dep,
  xkbcommon_dep,
  compat_proto_dep,
  compat_parser_dep,
]

# Shared runtime: parser bridge, interpreter, cairo/Pango widgets and the
# in-process applet API used by nscde-paneld (C1).
fvwmscript_core = static_library('fvwmscript-core',
  ['fvwmscript-wl.c', xdg_shell_header],
  dependencies : fvwmscript_core_deps,
  install : false)

fvwmscript_core_dep = declare_dependency(
  link_with : fvwmscript_core,
  include_directories : include_directories('.'),
  dependencies : fvwmscript_core_deps)

# Module frontend: the xdg-shell protocol code stays in the executable so
# the paneld copy does not collide with the core library.
executable('fvwmscript-wl',
  ['main.c', xdg_shell_code, xdg_shell_header],
  dependencies : [fvwmscript_core_dep],
  install : false)
