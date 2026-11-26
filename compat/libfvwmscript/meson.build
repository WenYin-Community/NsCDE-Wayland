cairo_dep = dependency('cairo')
pango_dep = dependency('pangocairo')
gobject_dep = dependency('gobject-2.0')
gdk_pixbuf_dep = dependency('gdk-pixbuf-2.0')
xkbcommon_dep = dependency('xkbcommon')

xdg_shell_gen = [
  gen_wayland_code.process(xdg_shell_xml),
  gen_wayland_header.process(xdg_shell_xml),
]

executable('fvwmscript-wl',
  ['fvwmscript-wl.c'] + xdg_shell_gen,
  dependencies : [
    wayland_dep,
    cairo_dep,
    pango_dep,
    gobject_dep,
    gdk_pixbuf_dep,
    xkbcommon_dep,
    compat_proto_dep,
    compat_parser_dep,
  ],
  install : false)
