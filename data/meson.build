install_data('defaults/strata.conf', 'defaults/keys.conf', install_dir : datadir / 'defaults')
install_data('software.list', install_dir : datadir)
install_data('strata-session', install_dir : get_option('bindir'), install_mode : 'rwxr-xr-x')
install_data('strata.desktop', install_dir : get_option('datadir') / 'wayland-sessions')
install_data('greetd/strata.toml', install_dir : get_option('sysconfdir') / 'greetd')
install_data('greetd/greetd-strata.conf', rename : 'strata.conf',
  install_dir : get_option('prefix') / 'lib/systemd/system/greetd.service.d')
install_data('pam/strata-lock', install_dir : get_option('sysconfdir') / 'pam.d')
