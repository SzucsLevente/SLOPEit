#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# STRATA ISO builder.
#
# Usage: sudo build/build-iso.sh [options]
#
#   --arch amd64|i386        target architecture (default amd64; i386 is experimental
#                            and needs --kernel-dir, see build/kernel-i686/)
#   --variant standard|free  standard includes redistributable non-free firmware;
#                            free contains only DFSG-free software (default standard)
#   --snapshot TIMESTAMP     snapshot.debian.org timestamp, e.g. 20261201T000000Z
#   --no-snapshot            use the live Debian mirror (faster, not reproducible)
#   --keyring FILE           OpenPGP keyring that verifies the Debian archive
#                            (default: the build host's debian-archive-keyring)
#   --kernel-dir DIR         directory with linux-image-strata-686-pae .debs (i386)
#   --out DIR                output directory (default build/out)
#   --work DIR               scratch directory (default build/work)
#   --keep-work              keep the root filesystem after the build
#   -h, --help
#
# Host requirements: Debian 13 (recommended, for reproducible output) or any
# recent Debian/Ubuntu with: mmdebstrap squashfs-tools xorriso grub-pc-bin
# grub-efi-amd64-bin grub-efi-ia32-bin mtools dosfstools meson ninja-build
# apt-utils, run as root. About 6 GB of free disk space.
set -euo pipefail

# shellcheck source=build/lib/common.sh
. "$(dirname "$0")/lib/common.sh"
load_conf
init_epoch

KEYRING="" KERNEL_DIR="" KEEP_WORK=0 EXTRA_PACKAGES="" NAME_SUFFIX=""
while [ $# -gt 0 ]; do
	case "$1" in
		--arch) ARCH=$2; shift 2 ;;
		--variant) VARIANT=$2; shift 2 ;;
		--snapshot) SNAPSHOT=$2; shift 2 ;;
		--no-snapshot) SNAPSHOT=""; shift ;;
		--keyring) KEYRING=$(realpath "$2"); shift 2 ;;
		--kernel-dir) KERNEL_DIR=$(realpath "$2"); shift 2 ;;
		--out) OUT_DIR=$2; shift 2 ;;
		--work) WORK_DIR=$2; shift 2 ;;
		--keep-work) KEEP_WORK=1; shift ;;
		# Measurement builds: more packages (comma separated) and a name
		# suffix, e.g. --extra-packages firefox-esr,evince --suffix measure
		--extra-packages) EXTRA_PACKAGES=$2; shift 2 ;;
		--suffix) NAME_SUFFIX=-$2; shift 2 ;;
		-h|--help) sed -n '3,24p' "$0"; exit 0 ;;
		*) die "unknown option: $1 (see --help)" ;;
	esac
done

case "$ARCH" in amd64|i386) ;; *) die "--arch must be amd64 or i386" ;; esac
case "$VARIANT" in standard|free) ;; *) die "--variant must be standard or free" ;; esac
case "$OUT_DIR" in /*) ;; *) OUT_DIR=$STRATA_ROOT/$OUT_DIR ;; esac
case "$WORK_DIR" in /*) ;; *) WORK_DIR=$STRATA_ROOT/$WORK_DIR ;; esac

[ "$(id -u)" -eq 0 ] || die "run as root (mmdebstrap needs to create device nodes and chroot)"
for c in mmdebstrap:mmdebstrap mksquashfs:squashfs-tools xorriso:xorriso mkfs.fat:dosfstools \
	 mcopy:mtools mmd:mtools dpkg-deb:dpkg apt-ftparchive:apt-utils gpgv:gpgv; do
	need_cmd "${c%%:*}" "${c#*:}"
done
if [ "$ARCH" = i386 ]; then
	[ -n "$KERNEL_DIR" ] || die "i386 needs --kernel-dir with the STRATA 686-pae kernel (build/kernel-i686/build-kernel.sh)"
	ls "$KERNEL_DIR"/linux-image-strata-686-pae_*.deb >/dev/null 2>&1 ||
		die "$KERNEL_DIR has no linux-image-strata-686-pae_*.deb"
	warn "the i386 build is experimental (ARCHITECTURE.md §1.3)"
fi

if [ -z "$KEYRING" ]; then
	for k in /usr/share/keyrings/debian-archive-keyring.pgp /usr/share/keyrings/debian-archive-keyring.gpg; do
		[ -r "$k" ] && { KEYRING=$k; break; }
	done
	[ -n "$KEYRING" ] || die "no Debian archive keyring found; install debian-archive-keyring or pass --keyring"
fi
# apt verifies most reliably with a trusted-keys directory (Dir::Etc::TrustedParts);
# a single --keyring file goes through apt's deprecated legacy path, which on
# some hosts intermittently fails with NO_PUBKEY for keys the file does contain.
KEYRING_DIR=$WORK_DIR/keyring.d
rm -rf "$KEYRING_DIR"
mkdir -p "$KEYRING_DIR"
if head -c 64 "$KEYRING" | grep -q 'BEGIN PGP'; then
	cp "$KEYRING" "$KEYRING_DIR/debian-archive-keyring.asc"
else
	cp "$KEYRING" "$KEYRING_DIR/debian-archive-keyring.gpg"
fi

if [ "$VARIANT" = free ]; then COMPONENTS=$COMPONENTS_FREE; else COMPONENTS=$COMPONENTS_NONFREE; fi
ISO_BASENAME="strata-${STRATA_VERSION}-${ARCH}-${VARIANT}${NAME_SUFFIX}"
BUILD_ID="strata-${STRATA_VERSION}-${ARCH}-${VARIANT}-${SOURCE_DATE_EPOCH}"
ROOTFS=$WORK_DIR/rootfs-$ARCH-$VARIANT
STAGING=$WORK_DIR/iso-$ARCH-$VARIANT
REPO=$OUT_DIR/repo-$ARCH

log "STRATA $STRATA_VERSION | $ARCH | $VARIANT | snapshot: ${SNAPSHOT:-none (live mirror)} | epoch $SOURCE_DATE_EPOCH"

# ---------------------------------------------------------------------------
log "1/6 STRATA packages"
"$STRATA_ROOT/packaging/build-debs.sh" --arch "$ARCH" --keyring "$KEYRING" --out "$OUT_DIR"
if [ -n "$KERNEL_DIR" ]; then
	cp "$KERNEL_DIR"/*.deb "$REPO/"
	(cd "$REPO" && apt-ftparchive packages . > Packages && xz -9kf Packages &&
	 apt-ftparchive -o APT::FTPArchive::Release::Origin=STRATA release . > Release)
fi

# The update source for STRATA's own packages, when it was built (needs the
# repository's public key, docs/UPDATES.md).
if compgen -G "$REPO/strata-archive-keyring_*.deb" >/dev/null; then
	EXTRA_PACKAGES="${EXTRA_PACKAGES:+$EXTRA_PACKAGES,}strata-archive-keyring"
fi

# ---------------------------------------------------------------------------
log "2/6 package selection"
lists=("$STRATA_ROOT/build/packages/base.list" "$STRATA_ROOT/build/packages/live.list"
       "$STRATA_ROOT/build/packages/firmware-free.list" "$STRATA_ROOT/build/packages/desktop.list"
       "$STRATA_ROOT/build/packages/apps.list")
[ "$VARIANT" = standard ] && lists+=("$STRATA_ROOT/build/packages/firmware-nonfree.list")
packages=$( (for l in "${lists[@]}"; do read_list "$l" "$ARCH"; done; tr ',' '\n' <<< "$EXTRA_PACKAGES" | { grep -v '^$' || true; }) |
	sort -u | paste -sd, -)
log "$(tr ',' '\n' <<< "$packages" | wc -l) packages requested"

if [ -n "$SNAPSHOT" ]; then
	mirror="$MIRROR_SNAPSHOT/$SNAPSHOT"
	security="$MIRROR_SECURITY_SNAPSHOT/$SNAPSHOT"
else
	mirror=$MIRROR_LIVE
	security=$MIRROR_SECURITY_LIVE
fi
# --skip=check/signed-by (below): mmdebstrap otherwise guesses the keyring from
# the build host and, if that differs from --keyring, pins the sources to the
# host's keyring, which on older hosts cannot verify a current Debian release.
sources="deb $mirror $SUITE $COMPONENTS
deb $mirror $SUITE-updates $COMPONENTS
deb $security $SUITE-security $COMPONENTS"

# ---------------------------------------------------------------------------
log "3/6 root filesystem (mmdebstrap)"
rm -rf "$ROOTFS"
mkdir -p "$WORK_DIR" "$OUT_DIR"
export STRATA_COMPONENTS=$COMPONENTS TARGET_MIRROR TARGET_SECURITY SUITE
# shellcheck disable=SC2016  # "$1" in hooks is expanded by mmdebstrap
mmdebstrap \
	--mode=root \
	--variant=minbase \
	--architectures="$ARCH" \
	--keyring="$KEYRING_DIR" \
	--skip=check/signed-by \
	--aptopt='APT::Install-Recommends "false"' \
	--aptopt='Acquire::Check-Valid-Until "false"' \
	--aptopt='Acquire::Retries "3"' \
	--dpkgopt='path-exclude=/usr/share/doc/*' \
	--dpkgopt='path-include=/usr/share/doc/*/copyright' \
	--dpkgopt='path-exclude=/usr/share/info/*' \
	--dpkgopt='path-exclude=/usr/share/lintian/*' \
	--include="$packages" \
	--setup-hook='mkdir -p "$1/etc/apt/sources.list.d"' \
	--setup-hook="echo 'deb [trusted=yes] copy://$REPO ./' > \"\$1/etc/apt/sources.list.d/strata-local.list\"" \
	--customize-hook="$STRATA_ROOT/build/hooks/customize.sh" \
	"$SUITE" "$ROOTFS" \
	"$sources"

kver=$(find "$ROOTFS/boot" -maxdepth 1 -name 'vmlinuz-*' -printf '%f\n' | sed 's/^vmlinuz-//' | sort -V | tail -n 1)
[ -n "$kver" ] || die "no kernel in the root filesystem"
[ -f "$ROOTFS/boot/initrd.img-$kver" ] || die "no initramfs for kernel $kver"
log "kernel $kver"

# ---------------------------------------------------------------------------
log "4/6 squashfs"
rm -rf "$STAGING"
mkdir -p "$STAGING/live" "$STAGING/boot/grub" "$STAGING/.disk"
cp "$ROOTFS/boot/vmlinuz-$kver" "$STAGING/live/vmlinuz"
cp "$ROOTFS/boot/initrd.img-$kver" "$STAGING/live/initrd.img"
# shellcheck disable=SC2016  # ${Package} is a dpkg-query field, not a shell variable
chroot "$ROOTFS" dpkg-query -W -f='${Package}\t${Version}\n' | LC_ALL=C sort > "$STAGING/live/filesystem.packages"
# Space the root filesystem needs: file sizes rounded up to 4 KiB blocks plus
# a block per directory. Not "du": how many blocks the build host gave each
# directory varies, and the image would differ between two builds.
find "$ROOTFS" -xdev -printf '%y %s\n' |
	awk '{ n += ($1 == "d") ? 4096 : int(($2 + 4095) / 4096) * 4096 } END { printf "%d\n", n }' > "$STAGING/live/filesystem.size"
# -reproducible and SOURCE_DATE_EPOCH give byte-identical images for identical trees.
mksquashfs "$ROOTFS" "$STAGING/live/filesystem.squashfs" \
	-noappend -reproducible -comp "$SQUASHFS_COMP" -Xcompression-level "$SQUASHFS_LEVEL" \
	-b "$SQUASHFS_BLOCK" -no-progress -quiet \
	-wildcards -e 'proc/*' 'sys/*' 'dev/*' 'run/*' 'tmp/*'

# ---------------------------------------------------------------------------
log "5/6 boot loader (GRUB, BIOS + UEFI)"
marker="$BUILD_ID"
: > "$STAGING/.disk/$marker"
printf '%s %s "%s" %s %s - build %s\n' "$STRATA_NAME" "$STRATA_VERSION" "$STRATA_CODENAME" \
	"$ARCH" "$VARIANT" "$(date -u -d "@$SOURCE_DATE_EPOCH" +%Y%m%d)" > "$STAGING/.disk/info"

grub_lib=$ROOTFS/usr/lib/grub
early=$WORK_DIR/early.cfg
sed "s|@MARKER@|$marker|" "$STRATA_ROOT/build/grub/early.cfg" > "$early"

title="$STRATA_NAME $STRATA_VERSION"
legacy=""
if [ "$ARCH" = i386 ]; then
	legacy="menuentry \"$title - Live, legacy CPU (Pentium M without PAE flag)\" --id legacy --hotkey=p {
	linux /live/vmlinuz $LIVE_CMDLINE forcepae
	initrd /live/initrd.img
}"
fi
cmdline_verbose=${LIVE_CMDLINE//quiet /}
cmdline_verbose=${cmdline_verbose//loglevel=3 /}
awk -v t="$title" -v c="$LIVE_CMDLINE" -v cv="$cmdline_verbose" -v l="$legacy" '
	{ gsub(/@TITLE@/, t); gsub(/@CMDLINE_VERBOSE@/, cv); gsub(/@CMDLINE@/, c)
	  if ($0 == "@LEGACY_ENTRY@") { if (l != "") print l; next } print }' \
	"$STRATA_ROOT/build/grub/grub.cfg.in" > "$STAGING/boot/grub/grub.cfg"

# GRUB binaries come from the target root filesystem (same version as the
# installed system's), not from the build host.
mkimage() { chroot "$ROOTFS" grub-mkimage "$@"; }
cp "$early" "$ROOTFS/tmp/early.cfg"

# BIOS: El Torito core image + modules; boot_hybrid.img makes the ISO bootable from USB.
mkdir -p "$STAGING/boot/grub/i386-pc"
cp "$grub_lib"/i386-pc/*.mod "$grub_lib"/i386-pc/*.lst "$STAGING/boot/grub/i386-pc/"
mkimage -O i386-pc-eltorito -p /boot/grub -c /tmp/early.cfg -o /tmp/eltorito.img \
	biosdisk iso9660 part_msdos part_gpt search search_fs_file configfile normal
mv "$ROOTFS/tmp/eltorito.img" "$STAGING/boot/grub/i386-pc/eltorito.img"
cp "$grub_lib/i386-pc/boot_hybrid.img" "$WORK_DIR/boot_hybrid.img"

efi_args=()
if [ "$ARCH" = amd64 ]; then
	mkdir -p "$STAGING/boot/grub/x86_64-efi" "$STAGING/boot/grub/i386-efi" "$STAGING/EFI/BOOT"
	cp "$grub_lib"/x86_64-efi/*.mod "$grub_lib"/x86_64-efi/*.lst "$STAGING/boot/grub/x86_64-efi/"
	cp "$grub_lib"/i386-efi/*.mod "$grub_lib"/i386-efi/*.lst "$STAGING/boot/grub/i386-efi/"
	efi_mods="part_gpt part_msdos fat iso9660 search search_fs_file configfile normal efi_gop efi_uga"
	# shellcheck disable=SC2086
	mkimage -O x86_64-efi -p /boot/grub -c /tmp/early.cfg -o /tmp/BOOTX64.EFI $efi_mods
	# 32-bit UEFI firmware on 64-bit CPUs (some Atom netbooks/tablets): mixed mode.
	# shellcheck disable=SC2086
	mkimage -O i386-efi -p /boot/grub -c /tmp/early.cfg -o /tmp/BOOTIA32.EFI $efi_mods
	mv "$ROOTFS/tmp/BOOTX64.EFI" "$ROOTFS/tmp/BOOTIA32.EFI" "$STAGING/EFI/BOOT/"

	# FAT image for El Torito EFI boot; fixed volume id and timestamps.
	efi_img=$STAGING/boot/grub/efi.img
	size_kb=$(( ( $(du -bc "$STAGING"/EFI/BOOT/*.EFI | tail -n 1 | cut -f1) / 1024 ) + 512 ))
	rm -f "$efi_img"
	mkfs.fat -C --invariant -i 53545241 -n STRATA_EFI "$efi_img" "$size_kb" >/dev/null
	touch -d "@$SOURCE_DATE_EPOCH" "$STAGING"/EFI/BOOT/*.EFI
	mmd -i "$efi_img" ::/EFI ::/EFI/BOOT
	mcopy -m -i "$efi_img" "$STAGING/EFI/BOOT/BOOTX64.EFI" "$STAGING/EFI/BOOT/BOOTIA32.EFI" ::/EFI/BOOT/
	efi_args=(--efi-boot boot/grub/efi.img -efi-boot-part --efi-boot-image)
fi
rm -f "$ROOTFS/tmp/early.cfg"

# ---------------------------------------------------------------------------
log "6/6 ISO image"
iso=$OUT_DIR/$ISO_BASENAME.iso
volid=$(printf 'STRATA_%s_%s' "${STRATA_VERSION//./_}" "${ARCH^^}" | cut -c1-32)
find "$STAGING" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
rm -f "$iso"
xorriso -as mkisofs \
	-iso-level 3 -full-iso9660-filenames -joliet -joliet-long -rational-rock \
	-volid "$volid" -appid "$STRATA_NAME $STRATA_VERSION" -publisher "STRATA" \
	--modification-date="$(date -u -d "@$SOURCE_DATE_EPOCH" +%Y%m%d%H%M%S00)" \
	-b boot/grub/i386-pc/eltorito.img -no-emul-boot -boot-load-size 4 -boot-info-table \
	--grub2-boot-info --grub2-mbr "$WORK_DIR/boot_hybrid.img" \
	"${efi_args[@]}" \
	--protective-msdos-label \
	-o "$iso" "$STAGING" 2>&1 | grep -vE '^(xorriso|libisofs|libburn).*(NOTE|UPDATE)|^Drive current' >&2 || true
[ -s "$iso" ] || die "xorriso failed"

(cd "$OUT_DIR" && sha256sum "$ISO_BASENAME.iso" > "$ISO_BASENAME.iso.sha256")
cp "$STAGING/live/filesystem.packages" "$OUT_DIR/$ISO_BASENAME.packages"
{
	echo "build_id=$BUILD_ID"
	echo "source_date_epoch=$SOURCE_DATE_EPOCH"
	echo "snapshot=${SNAPSHOT:-none}"
	echo "kernel=$kver"
	echo "git_commit=$(git -C "$STRATA_ROOT" rev-parse HEAD 2>/dev/null || echo unknown)"
	echo "host=$(. /etc/os-release && echo "$PRETTY_NAME")"
	echo "mmdebstrap=$(mmdebstrap --version | awk '{print $2}')"
	echo "squashfs_tools=$(mksquashfs -version 2>&1 | head -n 1 | awk '{print $3}')"
	echo "xorriso=$(xorriso -version 2>&1 | awk '/^xorriso version/ {print $4}')"
	echo "rootfs_bytes=$(cat "$STAGING/live/filesystem.size")"
	echo "squashfs_bytes=$(stat -c %s "$STAGING/live/filesystem.squashfs")"
	echo "iso_bytes=$(stat -c %s "$iso")"
} > "$OUT_DIR/$ISO_BASENAME.buildinfo"

[ "$KEEP_WORK" = 1 ] || rm -rf "$ROOTFS" "$STAGING"
log "done: $iso ($(human_size "$(stat -c %s "$iso")"), rootfs $(human_size "$(grep rootfs_bytes "$OUT_DIR/$ISO_BASENAME.buildinfo" | cut -d= -f2)"))"
