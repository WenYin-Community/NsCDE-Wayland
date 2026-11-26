# Vendored fvwm3 FvwmScript parser (bison/flex output) + compat shims.
#
# The upstream pre-generated script.c/scanner.c are compiled as-is. The
# compat config.h and shim.c satisfy the 10 libfvwm symbols the parser
# needs (see docs/phase2-parser-plan.md).

parser_include = include_directories('include')
fvwmscript_include = include_directories('../vendor/fvwm3/FvwmScript')
fvwm_root_include = include_directories('../vendor/fvwm3')
fvwm_libs_include = include_directories('../vendor/fvwm3/libs')

freetype_dep = dependency('freetype2')
fontconfig_dep = dependency('fontconfig')

compat_parser_lib = static_library('compat-parser',
  [
    'parser-entry.c',
    'shim.c',
    '../vendor/fvwm3/FvwmScript/script.c',
    '../vendor/fvwm3/FvwmScript/scanner.c',
    '../vendor/fvwm3/FvwmScript/libyywrap.c',
    '../vendor/fvwm3/libs/Parse.c',
    '../vendor/fvwm3/libs/Strings.c',
  ],
  include_directories : [
    parser_include,
    fvwm_root_include,
    fvwmscript_include,
    fvwm_libs_include,
  ],
  dependencies : [
    freetype_dep,
    fontconfig_dep,
  ],
  c_args : ['-D_GNU_SOURCE'])

compat_parser_dep = declare_dependency(
  link_with : compat_parser_lib,
  include_directories : [
    parser_include,
    include_directories('.'),
    fvwm_root_include,
    fvwmscript_include,
    fvwm_libs_include,
  ],
  dependencies : [freetype_dep, fontconfig_dep])

executable('compat-parse-probe',
  'probe.c',
  include_directories : [
    parser_include,
    fvwm_root_include,
    fvwmscript_include,
    fvwm_libs_include,
  ],
  dependencies : [
    freetype_dep,
    fontconfig_dep,
  ],
  link_with : compat_parser_lib,
  install : false)
