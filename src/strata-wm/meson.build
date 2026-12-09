wlroots = dependency('wlroots-0.18')
have_xwayland = wlroots.get_variable(pkgconfig : 'have_xwayland', default_value : 'false') == 'true' \
  and not get_option('xwayland').disabled()
deps = [
  libstrata_dep, libstrata_draw_dep, wlroots,
  dependency('wayland-server'), dependency('xkbcommon'), dependency('pixman-1'),
  dependency('fcft'), dependency('libinput'), dependency('libdrm'),
  cc.find_library('m'),
]
if have_xwayland
  deps += dependency('xcb-icccm')
endif
executable('strata-wm',
  'main.c', 'output.c', 'layer.c', 'view.c', 'xwayland.c', 'layout.c', 'ridge.c',
  'input.c', 'keys.c', 'anim.c', 'lock.c', 'protocols.c', 'ipc.c', 'stats.c',
  protocol_headers, strata_shell_code,
  c_args : ['-DHAVE_XWAYLAND=@0@'.format(have_xwayland ? 1 : 0)],
  dependencies : deps,
  install : true)
