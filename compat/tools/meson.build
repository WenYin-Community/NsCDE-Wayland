wsprobe_gen = [
  gen_wayland_code.process(ext_workspace_xml),
  gen_wayland_header.process(ext_workspace_xml),
]

executable('wsprobe',
  ['wsprobe.c'] + wsprobe_gen,
  dependencies : [wayland_dep],
  install : false)

wlwindow_gen = [
  gen_wayland_code.process(xdg_shell_xml),
  gen_wayland_header.process(xdg_shell_xml),
]

executable('wlwindow',
  ['wlwindow.c'] + wlwindow_gen,
  dependencies : [wayland_dep],
  install : false)

executable('sniitem',
  ['sniitem.c'],
  dependencies : [dependency('gio-2.0')],
  install : false)

wallpaper_gen = [
  gen_wayland_code.process(ext_workspace_xml),
  gen_wayland_header.process(ext_workspace_xml),
  gen_wayland_code.process('../panel/protocols/wlr-layer-shell-unstable-v1.xml'),
  gen_wayland_header.process('../panel/protocols/wlr-layer-shell-unstable-v1.xml'),
  gen_wayland_code.process(xdg_shell_xml),
  gen_wayland_header.process(xdg_shell_xml),
]

executable('nscde-wallpaper',
  ['wallpaper.c'] + wallpaper_gen,
  dependencies : [wayland_dep, dependency('cairo')],
  install : false)
