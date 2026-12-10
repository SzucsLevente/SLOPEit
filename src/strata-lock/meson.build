pam = cc.find_library('pam')
auth_deps = [libstrata_dep, libstrata_ui_dep, dependency('gio-2.0'), dependency('gio-unix-2.0')]
executable('strata-lock', 'lock.c', 'auth.c', dependencies : auth_deps + [pam], install : true)
executable('strata-greet', 'greet.c', 'auth.c', dependencies : auth_deps, install : true)
