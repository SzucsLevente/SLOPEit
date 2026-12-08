# SPDX-License-Identifier: GPL-3.0-or-later
executable('strata-prefetch', 'strata-prefetch.c', install : true, install_dir : libexecdir)
install_data('strata-prefetch.service', install_dir : unitdir)
install_data('80strata-prefetch', install_dir : get_option('sysconfdir') / 'apt' / 'apt.conf.d')
install_man('strata-prefetch.8')
