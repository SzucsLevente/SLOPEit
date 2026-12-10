#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Sanity checks on a built root filesystem (build/work/rootfs-*; keep it with
# build-iso.sh --keep-work). Catches corruption that would otherwise surface as
# odd runtime failures:
#   1. every symlink that a package ships is a symlink on disk (some sandboxed
#      tar wrappers silently store absolute symlinks as small regular files);
#   2. dpkg --verify reports no modified or missing package files;
#   3. no build-host leftovers (mmdebstrap options, local repository);
#   4. the desktop boots to the greetd login (desktop images only).
#
#   tests/check-rootfs.sh build/work/rootfs-amd64-standard
set -euo pipefail

ROOT=${1:?usage: $0 ROOTFS}
[ -d "$ROOT/var/lib/dpkg/info" ] || { echo "$ROOT is not a Debian root filesystem" >&2; exit 2; }
fail=0

echo "1/4 package symlinks"
bad=0
for list in "$ROOT"/var/lib/dpkg/info/*.list; do
	while IFS= read -r path; do
		[ -e "$ROOT$path" ] || [ -L "$ROOT$path" ] || continue
		# A regular file whose whole content is an absolute path, where the
		# package database expects a symlink target, is a converted symlink.
		if [ -f "$ROOT$path" ] && [ ! -L "$ROOT$path" ] && [ "$(stat -c %s "$ROOT$path")" -lt 256 ] &&
		   head -c 1 "$ROOT$path" | grep -q '^/' && [ "$(wc -l < "$ROOT$path")" -eq 0 ]; then
			target=$(cat "$ROOT$path")
			if [ -e "$ROOT$target" ] || [ -L "$ROOT$target" ]; then
				echo "   converted symlink: $path -> $target"
				bad=$((bad + 1))
			fi
		fi
	done < "$list"
done
echo "   $bad converted symlinks"
[ "$bad" -eq 0 ] || fail=1

echo "2/4 dpkg --verify"
# Excluded paths (documentation) and config files edited by the build are expected.
out=$(chroot "$ROOT" dpkg --verify 2>&1 | grep -vE ' c /etc/|^missing +/usr/share/(doc|info|lintian)(/|$)' || true)
if [ -n "$out" ]; then
	printf '%s\n' "$out" | sed 's/^/   /' | head -n 20
	echo "   $(printf '%s\n' "$out" | wc -l) problems"
	fail=1
else
	echo "   clean"
fi

echo "3/4 build leftovers"
for f in etc/apt/apt.conf.d/99mmdebstrap etc/dpkg/dpkg.cfg.d/99mmdebstrap \
	 etc/apt/sources.list.d/strata-local.list etc/apt/sources.list; do
	if [ -e "$ROOT/$f" ]; then echo "   leftover: /$f"; fail=1; fi
done
[ -s "$ROOT/etc/machine-id" ] && { echo "   /etc/machine-id is not empty"; fail=1; }

echo "4/4 login"
if [ -x "$ROOT/usr/bin/strata-greet" ]; then
	[ "$(readlink "$ROOT/etc/systemd/system/default.target")" = /usr/lib/systemd/system/graphical.target ] ||
		{ echo "   default target is not graphical.target"; fail=1; }
	[ -L "$ROOT/etc/systemd/system/display-manager.service" ] ||
		{ echo "   greetd is not enabled as the display manager"; fail=1; }
	grep -q '^command = "strata-wm --greeter"' "$ROOT/etc/greetd/strata.toml" ||
		{ echo "   /etc/greetd/strata.toml does not start strata-wm --greeter"; fail=1; }
	[ -e "$ROOT/etc/profile.d/zz-strata-autostart.sh" ] && { echo "   the old tty1 autostart is still installed"; fail=1; }
	echo "   greetd: $(grep -c '^\[initial_session\]' "$ROOT/etc/greetd/strata.toml") autologin section(s)"
else
	echo "   no desktop in this image"
fi
[ "$fail" -eq 0 ] && echo "rootfs OK" || echo "rootfs has problems"
exit "$fail"
