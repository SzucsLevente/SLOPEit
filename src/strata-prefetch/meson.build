# SPDX-License-Identifier: GPL-3.0-or-later
project('strata-prefetch', 'c',
  version : '0.2.0',
  license : 'GPL-3.0-or-later',
  meson_version : '>= 1.0',
  default_options : ['c_std=gnu11', 'warning_level=3', 'buildtype=release', 'b_ndebug=if-release'])

cc = meson.get_compiler('c')
add_project_arguments(cc.get_supported_arguments([
  '-D_FORTIFY_SOURCE=3', '-fstack-protector-strong', '-Wshadow', '-Wformat=2',
  '-Wno-unused-parameter',
]), language : 'c')

libexecdir = get_option('prefix') / 'lib' / 'strata'

executable('strata-prefetch', 'strata-prefetch.c',
  install : true,
  install_dir : libexecdir)

unitdir = get_option('prefix') / 'lib' / 'systemd' / 'system'
install_data('strata-prefetch.service', install_dir : unitdir)
install_data('80strata-prefetch', install_dir : get_option('sysconfdir') / 'apt' / 'apt.conf.d')
install_man('strata-prefetch.8')
