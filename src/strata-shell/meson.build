shell_sources = files(
  'main.c', 'spine.c', 'panels.c', 'lens.c', 'providers.c', 'math.c',
  'notify.c', 'system.c', 'overlay.c', 'icons.c', 'drives.c',
)
shell_libexecdir = get_option('prefix') / 'libexec' / 'strata'
executable('strata-shell', shell_sources,
  dependencies : [libstrata_dep, libstrata_ui_dep, dependency('gio-2.0'), dependency('gio-unix-2.0'),
                  dependency('libudev'), cc.find_library('m')],
  c_args : ['-DSTRATA_LIBEXECDIR="@0@"'.format(shell_libexecdir)],
  install : true)

# Separate process so the shell never maps gdk-pixbuf and librsvg (icons.c).
executable('strata-iconcache', 'strata-iconcache.c',
  dependencies : [dependency('glib-2.0'), dependency('gdk-pixbuf-2.0')],
  install : true, install_dir : shell_libexecdir)
