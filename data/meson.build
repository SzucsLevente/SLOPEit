install_data('defaults/strata.conf', 'defaults/keys.conf', install_dir : datadir / 'defaults')
install_data('strata-session', install_dir : get_option('bindir'), install_mode : 'rwxr-xr-x')
install_data('strata.desktop', install_dir : get_option('datadir') / 'wayland-sessions')
install_data('strata-autostart.sh', rename : 'zz-strata-autostart.sh',
  install_dir : get_option('sysconfdir') / 'profile.d')
