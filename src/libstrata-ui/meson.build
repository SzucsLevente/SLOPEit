ui_deps = [libstrata_draw_dep, dependency('wayland-client'), dependency('xkbcommon'), dependency('glib-2.0')]
libstrata_ui = static_library('strata-ui', 'ui.c', client_protocol_sources, dependencies : ui_deps)
libstrata_ui_dep = declare_dependency(link_with : libstrata_ui, include_directories : '.',
  sources : client_protocol_headers, dependencies : ui_deps)
