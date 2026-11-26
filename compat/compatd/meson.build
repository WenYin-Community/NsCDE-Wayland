ext_workspace_code = gen_wayland_code.process(ext_workspace_xml)
ext_workspace_header = gen_wayland_header.process(ext_workspace_xml)

foreign_toplevel_xml = 'protocols/wlr-foreign-toplevel-management-unstable-v1.xml'
foreign_toplevel_code = gen_wayland_code.process(foreign_toplevel_xml)
foreign_toplevel_header = gen_wayland_header.process(foreign_toplevel_xml)

executable('compatd',
  ['main.c', 'config.c', 'workspace.c', 'toplevel.c',
   ext_workspace_code, ext_workspace_header,
   foreign_toplevel_code, foreign_toplevel_header],
  dependencies : [compat_proto_dep, wayland_dep],
  install : false)
