executable('strata-install', 'install.c',
  dependencies : [libstrata_dep, dependency('gtk+-3.0'), cc.find_library('m')],
  install : true)
install_data('strata-install-backend', install_dir : get_option('prefix') / 'lib/strata', install_mode : 'rwxr-xr-x')
install_data('org.strata.install.policy', install_dir : get_option('datadir') / 'polkit-1/actions')
install_data('strata-install.desktop', install_dir : get_option('datadir') / 'applications')
