executable('strata-settings',
  'common.c', 'pages.c', 'look.c', 'system.c', 'input.c', 'media.c', 'network.c', 'bluetooth.c',
  'users.c', 'packages.c',
  dependencies : [libstrata_dep, dependency('gtk+-3.0'), dependency('json-glib-1.0'), cc.find_library('pam'),
                  cc.find_library('m')],
  install : true)
install_data('strata-settings.desktop', install_dir : get_option('datadir') / 'applications')
