#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build STRATA's own packages and index them as a local apt repository that
# build-iso.sh adds to the image build.
#
#   sudo packaging/build-debs.sh [--arch amd64|i386] [--keyring FILE] [--out DIR]
#
# Compiled code is built inside the Debian 13 builder chroot
# (build/builder/builder.sh), so it links against exactly the libraries the
# image ships; dpkg-shlibdeps computes the library dependencies.
# Output: build/out/repo-ARCH/*.deb, Packages(.xz), Release (DIR/repo-ARCH with --out;
# build-iso.sh --out passes its own output directory)
set -euo pipefail

# shellcheck source=build/lib/common.sh
. "$(dirname "$0")/../build/lib/common.sh"
load_conf
init_epoch

KEYRING=""
while [ $# -gt 0 ]; do
	case "$1" in
		--arch) ARCH=$2; shift 2 ;;
		--keyring) KEYRING=$(realpath "$2"); shift 2 ;;
		--out) OUT_DIR=$2; shift 2 ;;
		-h|--help) sed -n '3,13p' "$0"; exit 0 ;;
		*) die "unknown option: $1" ;;
	esac
done
case "$ARCH" in amd64|i386) ;; *) die "unsupported architecture: $ARCH" ;; esac
case "$OUT_DIR" in /*) ;; *) OUT_DIR=$STRATA_ROOT/$OUT_DIR ;; esac
REPO=$OUT_DIR/repo-$ARCH
STAGE=$STRATA_ROOT/build/work/stage-$ARCH
SHL=$STRATA_ROOT/build/work/shlibs-$ARCH

need_cmd dpkg-deb dpkg
need_cmd apt-ftparchive apt-utils
need_cmd xz xz-utils

BUILDER=$STRATA_ROOT/build/builder/builder.sh
builder() { "$BUILDER" --arch "$ARCH" "$@"; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/strata-debs.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
rm -rf "$REPO"
mkdir -p "$REPO"

# --- compile everything once, in the builder ---------------------------------
if [ -n "$KEYRING" ]; then builder --keyring "$KEYRING" create; else builder create; fi
log "compiling STRATA components ($ARCH, Debian $SUITE builder)"
# shellcheck disable=SC2016  # expanded inside the builder
builder run sh -c '
	set -e
	B=/src/build/work/meson-pkg-$1; S=/src/build/work/stage-$1
	rm -rf "$B" "$S"
	meson setup "$B" /src --prefix=/usr --sysconfdir=/etc --buildtype=release -Dstrip=true >/dev/null
	ninja -C "$B" >/dev/null
	DESTDIR="$S" meson install -C "$B" --quiet
' strata-compile "$ARCH"

# shlibs ARCH-INDEPENDENT-PATHS...: "shlibs:Depends" for staged binaries
shlibs() {
	rm -rf "$SHL" && mkdir -p "$SHL/debian"
	printf 'Source: strata\n\nPackage: strata\nArchitecture: any\n' > "$SHL/debian/control"
	local args=() f
	for f in "$@"; do args+=("-e/src/build/work/stage-$ARCH$f"); done
	# shellcheck disable=SC2016
	builder run sh -c 'cd "$1" && shift && dpkg-shlibdeps -O "$@" 2>/dev/null' shlibs \
		"/src/build/work/shlibs-$ARCH" "${args[@]}" | sed -n 's/^shlibs:Depends=//p'
}

# subst ARCH SHLIBS FILE: fill in @NAME@, @VERSION@, @CODENAME@, @ARCH@, @SHLIBS@
subst() {
	sed -i -e "s|@NAME@|$STRATA_NAME|g" -e "s|@VERSION@|$STRATA_VERSION|g" \
	       -e "s|@CODENAME@|$STRATA_CODENAME|g" -e "s|@ARCH@|$1|g" -e "s|@SHLIBS@|$2|g" "$3"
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

# take DEST PATH...: copy staged paths into a package tree
take() {
	local dest=$1 p; shift
	for p in "$@"; do
		[ -e "$STAGE$p" ] || die "missing in the staged install: $p"
		mkdir -p "$dest$(dirname "$p")"
		cp -a "$STAGE$p" "$dest$p"
	done
}

# finish_deb STAGE PACKAGE ARCH SHLIBS: control files, md5sums, fixed mtimes, build.
finish_deb() {
	local stage=$1 pkg=$2 arch=$3 deps=$4 src=$STRATA_ROOT/packaging/$2/DEBIAN f
	install -d -m 0755 "$stage/DEBIAN"
	cp "$src/control.in" "$stage/DEBIAN/control"
	subst "$arch" "$deps" "$stage/DEBIAN/control"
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

# --- strata-base (architecture independent, no compiled code) ------------------
p=$WORK/strata-base
cp -a "$STRATA_ROOT/packaging/strata-base/root" "$p"
subst all "" "$p/usr/lib/os-release"
write_copyright "$p" strata-base
finish_deb "$p" strata-base all ""

# --- strata-archive-keyring (needs the repository's public key) ----------------
# The apt source, signing key and pinning for STRATA's own repository, as a
# package so that a new key or address can arrive as an ordinary update.
# STRATA_REPO_KEY: another public key file (tests/updates-test.sh).
keyfile=${STRATA_REPO_KEY:-$STRATA_ROOT/packaging/keys/strata-archive-keyring.asc}
if [ -s "$keyfile" ] && [ -n "${STRATA_REPO_URL:-}" ]; then
	host=$(printf '%s\n' "$STRATA_REPO_URL" | sed -E 's|^[a-z]+://([^/:]+).*|\1|')
	p=$WORK/strata-archive-keyring
	cp -a "$STRATA_ROOT/packaging/strata-archive-keyring/root" "$p"
	install -D -m 0644 "$keyfile" "$p/usr/share/keyrings/strata-archive-keyring.asc"
	sed -i -e "s|@REPO_URL@|$STRATA_REPO_URL|g" -e "s|@REPO_HOST@|$host|g" -e "s|@SUITE@|$SUITE|g" \
		"$p/etc/apt/sources.list.d/strata.sources" "$p/etc/apt/preferences.d/strata" \
		"$p/etc/apt/apt.conf.d/52strata-unattended-upgrades"
	write_copyright "$p" strata-archive-keyring
	finish_deb "$p" strata-archive-keyring all ""
else
	log "no packaging/keys/strata-archive-keyring.asc: images get no STRATA update source (docs/UPDATES.md)"
fi

# --- strata-prefetch -------------------------------------------------------------
p=$WORK/strata-prefetch
take "$p" /usr/lib/strata/strata-prefetch /usr/lib/systemd/system/strata-prefetch.service \
	/etc/apt/apt.conf.d/80strata-prefetch /usr/share/man/man8/strata-prefetch.8
gzip -9n "$p/usr/share/man/man8/strata-prefetch.8"
install -d -m 0700 "$p/var/lib/strata-prefetch"
write_copyright "$p" strata-prefetch
finish_deb "$p" strata-prefetch "$ARCH" "$(shlibs /usr/lib/strata/strata-prefetch)"

# --- strata-theme ------------------------------------------------------------------
p=$WORK/strata-theme
take "$p" /usr/bin/strata-themegen /usr/share/strata/themes /usr/share/strata/theme-templates
write_copyright "$p" strata-theme
finish_deb "$p" strata-theme "$ARCH" "$(shlibs /usr/bin/strata-themegen)"

# --- strata-wm ---------------------------------------------------------------------
p=$WORK/strata-wm
take "$p" /usr/bin/strata-wm /usr/bin/strata-ctl /usr/bin/strata-bench /usr/bin/strata-session \
	/usr/share/wayland-sessions/strata.desktop /usr/share/strata/defaults
write_copyright "$p" strata-wm
finish_deb "$p" strata-wm "$ARCH" "$(shlibs /usr/bin/strata-wm /usr/bin/strata-ctl)"

# --- strata-shell (shell and lock screen) ------------------------------------------
p=$WORK/strata-shell
take "$p" /usr/bin/strata-shell /usr/bin/strata-lock /etc/pam.d/strata-lock /usr/libexec/strata/strata-polkit-agent \
	/usr/libexec/strata/strata-iconcache
write_copyright "$p" strata-shell
finish_deb "$p" strata-shell "$ARCH" "$(shlibs /usr/bin/strata-shell /usr/bin/strata-lock /usr/libexec/strata/strata-polkit-agent \
	/usr/libexec/strata/strata-iconcache)"

# --- strata-settings (Settings app, strata-admin) ------------------------------------
p=$WORK/strata-settings
take "$p" /usr/bin/strata-settings /usr/share/applications/strata-settings.desktop \
	/usr/libexec/strata/strata-admin /usr/share/polkit-1/actions/org.strata.admin.policy /usr/share/strata/software.list
write_copyright "$p" strata-settings
finish_deb "$p" strata-settings "$ARCH" "$(shlibs /usr/bin/strata-settings)"

# --- strata-install (installer, live system only) ------------------------------------
p=$WORK/strata-install
take "$p" /usr/bin/strata-install /usr/lib/strata/strata-install-backend \
	/usr/share/polkit-1/actions/org.strata.install.policy /usr/share/applications/strata-install.desktop
write_copyright "$p" strata-install
finish_deb "$p" strata-install "$ARCH" "$(shlibs /usr/bin/strata-install)"

# --- strata-greet (login screen) ---------------------------------------------------
p=$WORK/strata-greet
take "$p" /usr/bin/strata-greet /etc/greetd/strata.toml /usr/lib/systemd/system/greetd.service.d/strata.conf
write_copyright "$p" strata-greet
finish_deb "$p" strata-greet "$ARCH" "$(shlibs /usr/bin/strata-greet)"

# --- strata-fonts (data only) ---------------------------------------------------------
p=$WORK/strata-fonts
cp -a "$STRATA_ROOT/packaging/strata-fonts/root" "$p"
install -D -m 0644 "$STRATA_ROOT/assets/fonts/lexend/Lexend[wght].ttf" "$p/usr/share/fonts/truetype/strata/Lexend[wght].ttf"
install -d "$p/etc/fonts/conf.d" "$p/usr/share/doc/strata-fonts"
ln -s ../../../usr/share/fontconfig/conf.avail/60-strata.conf "$p/etc/fonts/conf.d/60-strata.conf"
{
	echo "Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/"
	echo "Upstream-Name: strata-fonts"
	echo
	echo "Files: usr/share/fonts/truetype/strata/*"
	echo "Copyright: 2018 The Lexend Project Authors (https://github.com/googlefonts/lexend)"
	echo "License: OFL-1.1"
	sed 's/^$/./; s/^/ /' "$STRATA_ROOT/assets/fonts/lexend/OFL.txt"
	echo
	echo "Files: usr/share/fontconfig/*"
	echo "Copyright: $(date -u -d "@$SOURCE_DATE_EPOCH" +%Y) STRATA developers"
	echo "License: GPL-3.0-or-later"
	echo " On Debian systems, see /usr/share/common-licenses/GPL-3."
} > "$p/usr/share/doc/strata-fonts/copyright"
finish_deb "$p" strata-fonts all ""

# --- repository index ------------------------------------------------------------------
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
