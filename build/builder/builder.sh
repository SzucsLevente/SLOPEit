#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Debian 13 build environment for STRATA's compiled components.
#
# STRATA's C code must compile against Debian 13's libraries (wlroots 0.18,
# wayland, fcft, glibc), whatever the build host is. This script keeps a small
# Debian 13 chroot (mmdebstrap --variant=buildd) under build/cache/ and runs
# commands in it with the repository mounted at /src.
#
#   build/builder/builder.sh [--arch amd64|i386] [--keyring FILE] create
#   build/builder/builder.sh [--arch amd64|i386] run COMMAND [ARGS...]
#   build/builder/builder.sh [--arch amd64|i386] shell
#
# "create" is cheap when the chroot exists and the package list is unchanged.
# Mounts live in a private mount namespace (unshare -m) and vanish on exit.
set -euo pipefail

# shellcheck source=build/lib/common.sh
. "$(dirname "$0")/../lib/common.sh"
load_conf

KEYRING=""
while [ $# -gt 0 ]; do
	case "$1" in
		--arch) ARCH=$2; shift 2 ;;
		--keyring) KEYRING=$(realpath "$2"); shift 2 ;;
		*) break ;;
	esac
done
cmd=${1:-}
[ -n "$cmd" ] || die "usage: $0 [--arch A] [--keyring F] create|run CMD|shell"
shift

CHROOT=$STRATA_ROOT/build/cache/builder-$SUITE-$ARCH
PKGLIST=$STRATA_ROOT/build/builder/packages.list

# Build and test dependencies (the test tools run the compositor headless).
deps=$(read_list "$PKGLIST" "$ARCH" | paste -sd, -)
stamp=$(printf '%s %s %s' "$SUITE" "$ARCH" "$deps" | sha256sum | cut -c1-16)

create() {
	if [ -f "$CHROOT/.strata-builder" ] && [ "$(cat "$CHROOT/.strata-builder")" = "$stamp" ]; then
		log "builder $SUITE/$ARCH is up to date"
		return
	fi
	[ "$(id -u)" -eq 0 ] || die "creating the builder needs root"
	need_cmd mmdebstrap mmdebstrap
	if [ -z "$KEYRING" ]; then
		for k in /usr/share/keyrings/debian-archive-keyring.pgp /usr/share/keyrings/debian-archive-keyring.gpg; do
			[ -r "$k" ] && { KEYRING=$k; break; }
		done
	fi
	[ -n "$KEYRING" ] || die "no Debian archive keyring; pass --keyring"
	local kdir=$STRATA_ROOT/build/cache/builder-keyring.d
	rm -rf "$kdir" && mkdir -p "$kdir"
	cp "$KEYRING" "$kdir/debian-archive-keyring.gpg"
	local mirror=$MIRROR_LIVE
	[ -n "$SNAPSHOT" ] && mirror="$MIRROR_SNAPSHOT/$SNAPSHOT"
	log "creating Debian $SUITE/$ARCH builder in $CHROOT"
	rm -rf "$CHROOT"
	mkdir -p "$(dirname "$CHROOT")"
	mmdebstrap --mode=root --variant=buildd --architectures="$ARCH" \
		--keyring="$kdir" --skip=check/signed-by \
		--aptopt='APT::Install-Recommends "false"' --aptopt='Acquire::Check-Valid-Until "false"' \
		--include="$deps" "$SUITE" "$CHROOT" \
		"deb $mirror $SUITE main
deb $mirror $SUITE-updates main"
	mkdir -p "$CHROOT/src"
	printf '%s\n' "$stamp" > "$CHROOT/.strata-builder"
}

run_in() {
	[ -f "$CHROOT/.strata-builder" ] || die "no builder; run: $0 --arch $ARCH create"
	[ "$(id -u)" -eq 0 ] || die "running in the builder needs root (chroot)"
	# shellcheck disable=SC2016  # expanded by the inner shell
	unshare -m -- sh -c '
		set -e
		c=$1; src=$2; shift 2
		mount --make-rprivate /
		mount --bind "$src" "$c/src"
		mount -t proc proc "$c/proc"
		mount --rbind /dev "$c/dev"
		mount -t tmpfs tmpfs "$c/tmp"
		mount -t tmpfs tmpfs "$c/run"
		exec chroot "$c" /usr/bin/env -i HOME=/root TERM="${TERM:-dumb}" \
			PATH=/usr/sbin:/usr/bin:/sbin:/bin LC_ALL=C.UTF-8 \
			SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-}" "$@"
	' strata-builder "$CHROOT" "$STRATA_ROOT" "$@"
}

case "$cmd" in
	create) create ;;
	run) run_in "$@" ;;
	shell) run_in /bin/bash -l ;;
	*) die "unknown command: $cmd" ;;
esac
