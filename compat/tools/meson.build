wsprobe_gen = [
  gen_wayland_code.process(ext_workspace_xml),
  gen_wayland_header.process(ext_workspace_xml),
]

executable('wsprobe',
  ['wsprobe.c'] + wsprobe_gen,
  dependencies : [wayland_dep],
  install : false)
