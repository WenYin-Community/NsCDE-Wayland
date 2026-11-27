layer_shell_xml = 'protocols/wlr-layer-shell-unstable-v1.xml'

layer_shell_gen = [
  gen_wayland_code.process(layer_shell_xml),
  gen_wayland_header.process(layer_shell_xml),
  gen_wayland_code.process(xdg_shell_xml),
  gen_wayland_header.process(xdg_shell_xml),
]

executable('nscde-paneld',
  ['paneld.c', 'actions.c', 'sni.c'] + layer_shell_gen,
  dependencies : [
    wayland_dep,
    dependency('cairo'),
    dependency('pangocairo'),
    dependency('gobject-2.0'),
    dependency('gio-2.0'),
    compat_parser_dep,
    fvwmscript_core_dep,
    fb_dep,
    compat_proto_dep,
  ],
  link_with : [compatd_config_lib],
  install : false)
