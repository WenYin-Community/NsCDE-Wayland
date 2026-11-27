fb_inc = include_directories(
  '../parser/include',
  '../vendor/fvwm3',
  '../vendor/fvwm3/FvwmButtons',
)

fb_lib = static_library('compat-fvwmbuttons',
  [
    'shim.c',
    'render-shim.c',
    'render-support.c',
    'layout.c',
    '../vendor/fvwm3/FvwmButtons/parse.c',
    '../vendor/fvwm3/FvwmButtons/button.c',
    '../vendor/fvwm3/FvwmButtons/misc.c',
    '../vendor/fvwm3/FvwmButtons/draw.c',
    '../vendor/fvwm3/FvwmButtons/icons.c',
  ],
  include_directories : fb_inc,
  c_args : ['-D_GNU_SOURCE'],
  dependencies : [
    dependency('freetype2'),
    dependency('fontconfig'),
    dependency('cairo'),
    dependency('pangocairo'),
    dependency('gdk-pixbuf-2.0'),
    compat_parser_dep,
  ],
)

fb_dep = declare_dependency(
  link_with : fb_lib,
  include_directories : fb_inc,
  dependencies : [compat_parser_dep],
)

compatd_config_lib = static_library('compatd-config',
  ['../compatd/config.c'],
  include_directories : [
    include_directories('../compatd'),
    include_directories('../proto'),
  ],
  dependencies : [compat_proto_dep],
)

executable('fb-layout-probe',
  ['fbprobe.c'],
  link_with : [fb_lib, compatd_config_lib],
  dependencies : [compat_proto_dep],
  install : false,
)
