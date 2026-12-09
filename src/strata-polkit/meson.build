executable('strata-polkit-agent', 'agent.c',
  dependencies : [libstrata_dep, libstrata_ui_dep, dependency('polkit-agent-1'), dependency('gio-unix-2.0')],
  install : true, install_dir : get_option('prefix') / 'libexec/strata')
