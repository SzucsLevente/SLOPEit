#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build the STRATA i686 (686-pae) kernel from Debian 13's kernel source.
#
# Debian 13 ships no 32-bit kernel. This script takes the same source and the
# same configuration as Debian's amd64 kernel, switches it to 32-bit PAE
# (config-686-pae) and packages it, plus a stable metapackage name
# (linux-image-strata-686-pae) that build/packages/base.list refers to.
#
#   build/kernel-i686/build-kernel.sh [--keyring FILE] [--jobs N] [--out DIR]
#
# Every download is verified: InRelease with gpgv against the Debian archive
# keyring, Packages.xz against InRelease, each .deb against Packages.
# Needs: build-essential bc bison flex libssl-dev libelf-dev cpio kmod rsync
# dpkg-dev gpgv xz-utils curl. Takes 1-3 hours on 4 cores; ~25 GB disk.
#
# Status: experimental and not yet tested on real 32-bit hardware.
set -euo pipefail

# shellcheck source=build/lib/common.sh
. "$(dirname "$0")/../lib/common.sh"
load_conf
init_epoch

KEYRING=/usr/share/keyrings/debian-archive-keyring.pgp
JOBS=$(nproc)
OUT=$STRATA_ROOT/$OUT_DIR/kernel-i386
while [ $# -gt 0 ]; do
	case "$1" in
		--keyring) KEYRING=$(realpath "$2"); shift 2 ;;
		--jobs) JOBS=$2; shift 2 ;;
		--out) OUT=$(realpath -m "$2"); shift 2 ;;
		-h|--help) sed -n '3,19p' "$0"; exit 0 ;;
		*) die "unknown option: $1" ;;
	esac
done
for c in curl:curl gpgv:gpgv xz:xz-utils make:make gcc:gcc bc:bc bison:bison flex:flex \
	 dpkg-deb:dpkg rsync:rsync; do
	need_cmd "${c%%:*}" "${c#*:}"
done
[ -r "$KEYRING" ] || die "keyring $KEYRING not found (pass --keyring)"

if [ -n "$SNAPSHOT" ]; then MIRROR="$MIRROR_SNAPSHOT/$SNAPSHOT"; else MIRROR=$MIRROR_LIVE; fi
WORK=$STRATA_ROOT/$WORK_DIR/kernel-i686
mkdir -p "$WORK" "$OUT"
cd "$WORK"

# --- verified downloads -------------------------------------------------------
log "verifying $SUITE InRelease from $MIRROR"
curl -fsSL -o InRelease "$MIRROR/dists/$SUITE/InRelease"
gpgv --keyring "$KEYRING" --output Release InRelease 2>/dev/null || die "InRelease signature check failed"

# fetch_index COMPONENT ARCH -> Packages-COMPONENT-ARCH (verified)
fetch_index() {
	local path="$1/binary-$2/Packages.xz" want got
	want=$(awk -v p="$path" '/^SHA256:/ { s = 1; next } /^[A-Za-z]/ { s = 0 } s && $3 == p { print $1 }' Release)
	[ -n "$want" ] || die "$path not listed in Release"
	curl -fsSL -o "Packages-$1-$2.xz" "$MIRROR/dists/$SUITE/$path"
	got=$(sha256sum "Packages-$1-$2.xz" | cut -d' ' -f1)
	[ "$want" = "$got" ] || die "checksum mismatch for $path"
	xz -dkf "Packages-$1-$2.xz"
}
# fetch_deb INDEX PACKAGE -> prints the local .deb path (verified)
fetch_deb() {
	local idx=$1 pkg=$2 fields file sum
	fields=$(awk -v p="$pkg" '$0 == "Package: " p { f = 1 } f && /^Filename:/ { fn = $2 } f && /^SHA256:/ { sh = $2 } f && /^$/ { print fn, sh; exit }' "$idx")
	file=${fields% *} sum=${fields#* }
	[ -n "$file" ] || die "$pkg not found in $idx"
	[ -f "${file##*/}" ] || curl -fsSL -o "${file##*/}" "$MIRROR/$file"
	[ "$(sha256sum "${file##*/}" | cut -d' ' -f1)" = "$sum" ] || die "checksum mismatch for $pkg"
	printf '%s\n' "${file##*/}"
}
fetch_index main all
fetch_index main amd64

# Newest 6.12 source and the matching Debian amd64 image (for its .config).
src_pkg=linux-source-6.12
src_ver=$(awk -v p="$src_pkg" '$0 == "Package: " p { f = 1 } f && /^Version:/ { print $2; exit }' Packages-main-all)
upstream=${src_ver%-*}
img_pkg=$(grep -E "^Package: linux-image-${upstream//./\\.}\+deb13-amd64$" Packages-main-amd64 | head -n 1 | cut -d' ' -f2)
[ -n "$img_pkg" ] || die "no Debian amd64 image for $upstream (needed for its configuration)"
log "source $src_pkg $src_ver, configuration from $img_pkg"

src_deb=$(fetch_deb Packages-main-all "$src_pkg")
img_deb=$(fetch_deb Packages-main-amd64 "$img_pkg")

# --- source tree and configuration -------------------------------------------
rm -rf src img linux
mkdir src img
dpkg-deb -x "$src_deb" src
dpkg-deb -x "$img_deb" img
tar -xf src/usr/src/linux-source-6.12.tar.xz
mv linux-source-6.12 linux
cp img/boot/config-* linux/.config

cd linux
make ARCH=i386 olddefconfig >/dev/null
scripts/kconfig/merge_config.sh -m -O . .config "$STRATA_ROOT/build/kernel-i686/config-686-pae" >/dev/null
make ARCH=i386 olddefconfig >/dev/null
for opt in CONFIG_X86_32=y CONFIG_X86_PAE=y CONFIG_M686=y CONFIG_DRM_GMA500=m; do
	grep -qx "$opt" .config || die "configuration check failed: $opt is not set"
done

# --- build ----------------------------------------------------------------------
pkgver="${src_ver}+strata1"
log "building ${upstream}-strata-686-pae with $JOBS jobs (this takes a while)"
make ARCH=i386 -j"$JOBS" KBUILD_BUILD_TIMESTAMP="@$SOURCE_DATE_EPOCH" \
	KBUILD_BUILD_USER=strata KBUILD_BUILD_HOST=strata \
	KDEB_PKGVERSION="$pkgver" KDEB_SOURCENAME=linux-strata bindeb-pkg
cd ..

kpkg=$(find . -maxdepth 1 -name "linux-image-${upstream}-strata-686-pae_*_i386.deb" ! -name '*-dbg_*' | head -n 1)
[ -n "$kpkg" ] || die "bindeb-pkg produced no image package"
cp linux-image-*-strata-686-pae_*_i386.deb linux-headers-*-strata-686-pae_*_i386.deb "$OUT/" 2>/dev/null || true
rm -f "$OUT"/linux-image-*-dbg_*.deb

# --- stable metapackage name --------------------------------------------------
meta=$WORK/meta
rm -rf "$meta"
mkdir -p "$meta/DEBIAN"
cat > "$meta/DEBIAN/control" <<CTRL
Package: linux-image-strata-686-pae
Version: $pkgver
Architecture: i386
Maintainer: STRATA developers <noreply@strata.invalid>
Section: kernel
Priority: optional
Depends: linux-image-${upstream}-strata-686-pae (= $pkgver), initramfs-tools
Description: STRATA kernel for 32-bit x86 (686, PAE) - metapackage
 Depends on the newest STRATA 686-pae kernel, built from Debian 13's kernel
 source with Debian's configuration converted to 32-bit.
CTRL
find "$meta" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
dpkg-deb --root-owner-group --build "$meta" "$OUT/linux-image-strata-686-pae_${pkgver}_i386.deb" >/dev/null
log "kernel packages in $OUT:"
ls -1 "$OUT" >&2
