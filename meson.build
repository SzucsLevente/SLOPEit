# SPDX-License-Identifier: GPL-3.0-or-later
# STRATA: all compiled components in one Meson project.
project('strata', 'c',
  version : '0.7',
  license : 'GPL-3.0-or-later',
  meson_version : '>= 1.0',
  default_options : ['c_std=gnu11', 'warning_level=2', 'buildtype=release', 'b_ndebug=if-release'])

cc = meson.get_compiler('c')
add_project_arguments(cc.get_supported_arguments([
  '-D_FORTIFY_SOURCE=3', '-fstack-protector-strong', '-Wformat=2',
  '-Wno-unused-parameter', '-Wno-missing-field-initializers',
  '-DWLR_USE_UNSTABLE', '-DSTRATA_VERSION="@0@"'.format(meson.project_version()),
]), language : 'c')

datadir = get_option('prefix') / get_option('datadir') / 'strata'
libexecdir = get_option('prefix') / 'lib' / 'strata'
unitdir = get_option('prefix') / 'lib' / 'systemd' / 'system'

subdir('src/libstrata')
subdir('src/strata-prefetch')
if get_option('desktop')
  subdir('src/protocols')
  subdir('src/libstrata-draw')
  subdir('src/libstrata-ui')
  subdir('src/strata-wm')
  subdir('src/strata-shell')
  subdir('src/strata-lock')
  subdir('src/strata-polkit')
  subdir('src/strata-settings')
  subdir('src/strata-install')
  subdir('src/strata-admin')
  subdir('src/strata-ctl')
  subdir('src/strata-bench')
  subdir('src/strata-themegen')
  subdir('data')
  subdir('theme')
endif
