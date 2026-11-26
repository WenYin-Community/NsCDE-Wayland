ext_workspace_code = gen_wayland_code.process(ext_workspace_xml)
ext_workspace_header = gen_wayland_header.process(ext_workspace_xml)

executable('compatd',
  ['main.c', 'config.c', 'workspace.c',
   ext_workspace_code, ext_workspace_header],
  dependencies : [compat_proto_dep, wayland_dep],
  install : false)
