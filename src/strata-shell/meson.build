shell_sources = files(
  'main.c', 'spine.c', 'panels.c', 'lens.c', 'providers.c', 'math.c',
  'notify.c', 'system.c', 'overlay.c',
)
executable('strata-shell', shell_sources,
  dependencies : [libstrata_dep, libstrata_ui_dep, dependency('gio-2.0'), dependency('gio-unix-2.0'),
                  dependency('libudev'), cc.find_library('m')],
  install : true)
