#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build STRATA's own packages and index them as a local apt repository that
# build-iso.sh adds to the image build.
#
#   packaging/build-debs.sh [--arch amd64|i386] [--repo DIR]
#
# Output: DIR/*.deb, DIR/Packages(.xz), DIR/Release
set -euo pipefail

# shellcheck source=build/lib/common.sh
. "$(dirname "$0")/../build/lib/common.sh"
load_conf
init_epoch

REPO="$STRATA_ROOT/$OUT_DIR/repo-$ARCH"
while [ $# -gt 0 ]; do
	case "$1" in
		--arch) ARCH=$2; shift 2 ;;
		--repo) REPO=$2; shift 2 ;;
		-h|--help) sed -n '3,9p' "$0"; exit 0 ;;
		*) die "unknown option: $1" ;;
	esac
done
case "$ARCH" in amd64|i386) ;; *) die "unsupported architecture: $ARCH" ;; esac
REPO="$STRATA_ROOT/$OUT_DIR/repo-$ARCH"

need_cmd dpkg-deb dpkg
need_cmd apt-ftparchive apt-utils
need_cmd meson
need_cmd ninja ninja-build
need_cmd xz xz-utils

WORK=$(mktemp -d "${TMPDIR:-/tmp}/strata-debs.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
rm -rf "$REPO"
mkdir -p "$REPO"

# subst FILE: fill in @NAME@, @VERSION@, @CODENAME@, @ARCH@ in place
subst() {
	sed -i -e "s|@NAME@|$STRATA_NAME|g" -e "s|@VERSION@|$STRATA_VERSION|g" \
	       -e "s|@CODENAME@|$STRATA_CODENAME|g" -e "s|@ARCH@|$1|g" "$2"
}

write_copyright() { # STAGE PACKAGE
	install -d "$1/usr/share/doc/$2"
	cat > "$1/usr/share/doc/$2/copyright" <<-EOF
	Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
	Upstream-Name: $2
	Source: STRATA (see the project repository)

	Files: *
	Copyright: $(date -u -d "@$SOURCE_DATE_EPOCH" +%Y) STRATA developers
	License: GPL-3.0-or-later
	 This program is free software: you can redistribute it and/or modify it
	 under the terms of the GNU General Public License as published by the Free
	 Software Foundation, either version 3 of the License, or (at your option)
	 any later version.
	 .
	 On Debian systems, the complete text of the GNU General Public License
	 version 3 can be found in /usr/share/common-licenses/GPL-3.
	EOF
}

# finish_deb STAGE PACKAGE ARCH: control files, md5sums, fixed mtimes, build.
finish_deb() {
	local stage=$1 pkg=$2 arch=$3 src=$STRATA_ROOT/packaging/$2/DEBIAN f
	install -d -m 0755 "$stage/DEBIAN"
	cp "$src/control.in" "$stage/DEBIAN/control"
	subst "$arch" "$stage/DEBIAN/control"
	for f in preinst postinst prerm postrm conffiles; do
		[ -e "$src/$f" ] && install -m "$([ "$f" = conffiles ] && echo 0644 || echo 0755)" "$src/$f" "$stage/DEBIAN/$f"
	done
	printf 'Installed-Size: %s\n' "$(du -sk --exclude=DEBIAN "$stage" | cut -f1)" >> "$stage/DEBIAN/control"
	(cd "$stage" && find . -path ./DEBIAN -prune -o -type f -printf '%P\0' | LC_ALL=C sort -z |
		xargs -0r md5sum) > "$stage/DEBIAN/md5sums"
	[ -s "$stage/DEBIAN/md5sums" ] || rm -f "$stage/DEBIAN/md5sums"
	find "$stage" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
	dpkg-deb --root-owner-group -Zxz --build "$stage" "$REPO/${pkg}_${STRATA_VERSION}_${arch}.deb" >/dev/null
	log "built ${pkg}_${STRATA_VERSION}_${arch}.deb"
}

# --- strata-base (architecture independent) ---------------------------------
stage=$WORK/strata-base
cp -a "$STRATA_ROOT/packaging/strata-base/root" "$stage"
subst all "$stage/usr/lib/os-release"
write_copyright "$stage" strata-base
finish_deb "$stage" strata-base all

# --- strata-prefetch (C) -----------------------------------------------------
stage=$WORK/strata-prefetch
cc_flags=()
if [ "$ARCH" = i386 ] && [ "$(dpkg --print-architecture)" != i386 ]; then
	# Needs gcc-multilib (or a native i386 build chroot).
	cc_flags=(-m32)
	echo 'int main(void){return 0;}' > "$WORK/t.c"
	cc -m32 "$WORK/t.c" -o "$WORK/t" 2>/dev/null || die "i386 build needs gcc-multilib on this host"
fi
CC="cc ${cc_flags[*]}" meson setup "$WORK/build-prefetch" "$STRATA_ROOT/src/strata-prefetch" \
	--prefix=/usr --sysconfdir=/etc --buildtype=release -Dstrip=true >/dev/null
ninja -C "$WORK/build-prefetch" >/dev/null
DESTDIR="$stage" meson install -C "$WORK/build-prefetch" --no-rebuild --quiet
gzip -9n "$stage/usr/share/man/man8/strata-prefetch.8"
install -d -m 0700 "$stage/var/lib/strata-prefetch"
write_copyright "$stage" strata-prefetch
finish_deb "$stage" strata-prefetch "$ARCH"

# --- repository index --------------------------------------------------------
(
	cd "$REPO"
	apt-ftparchive packages . > Packages
	xz -9k Packages
	apt-ftparchive \
		-o APT::FTPArchive::Release::Origin=STRATA \
		-o APT::FTPArchive::Release::Label=STRATA-local \
		-o APT::FTPArchive::Release::Suite=local \
		-o "APT::FTPArchive::Release::Date=$(LC_ALL=C date -u -R -d "@$SOURCE_DATE_EPOCH")" \
		release . > Release
)
log "local repository ready: $REPO"
