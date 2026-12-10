libstrata_draw = static_library('strata-draw', 'draw.c',
  dependencies : [dependency('pixman-1'), dependency('fcft'), cc.find_library('m')])
libstrata_draw_dep = declare_dependency(link_with : libstrata_draw, include_directories : '.',
  dependencies : [dependency('pixman-1'), dependency('fcft'), cc.find_library('m')])
