libm = cc.find_library('m')
libstrata = static_library('strata', 'ini.c', 'theme.c', 'config.c', dependencies : libm)
libstrata_dep = declare_dependency(link_with : libstrata, include_directories : '.', dependencies : libm)
