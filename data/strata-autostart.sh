# SPDX-License-Identifier: GPL-3.0-or-later
# /etc/profile.d/zz-strata-autostart.sh
# Start the STRATA desktop after a text login on the first virtual terminal.
# Temporary until the greeter (greetd + strata-greet) arrives in Phase 4.
# Boot with "strata.text" to stay on the text console.
if [ "$(tty 2>/dev/null)" = /dev/tty1 ] && [ -z "${WAYLAND_DISPLAY:-}" ] &&
   [ -z "${STRATA_SESSION_STARTED:-}" ] && ! grep -qw strata.text /proc/cmdline &&
   command -v strata-session >/dev/null 2>&1; then
	export STRATA_SESSION_STARTED=1
	strata-session
	echo "STRATA exited. Type 'strata-session' to start it again."
fi
