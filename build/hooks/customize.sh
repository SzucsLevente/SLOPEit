#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# mmdebstrap customize hook: runs once all packages are installed.
#   $1 = root filesystem directory
# Environment (exported by build-iso.sh): STRATA_COMPONENTS, TARGET_MIRROR,
# TARGET_SECURITY, SUITE, SOURCE_DATE_EPOCH.
set -euo pipefail

ROOT=$1
[ -d "$ROOT/etc" ] || { echo "customize.sh: $ROOT is not a root filesystem" >&2; exit 1; }
# SOURCE_DATE_EPOCH reaches the tools inside (mkinitramfs, appstreamcli) so
# that two builds of one tree give the same files.
in_root() { chroot "$ROOT" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LC_ALL=C.UTF-8 \
	SOURCE_DATE_EPOCH="$SOURCE_DATE_EPOCH" "$@"; }

echo "I: STRATA customize: identity"
echo strata > "$ROOT/etc/hostname"
cat > "$ROOT/etc/hosts" <<'EOF'
127.0.0.1	localhost
127.0.1.1	strata
::1		localhost ip6-localhost ip6-loopback
ff02::1		ip6-allnodes
ff02::2		ip6-allrouters
EOF

echo "I: STRATA customize: locale"
# Only the default locale is compiled into the image; live-config and the
# installer generate others on demand.
printf 'en_US.UTF-8 UTF-8\n' > "$ROOT/etc/locale.gen"
in_root locale-gen >/dev/null
printf 'LANG=en_US.UTF-8\n' > "$ROOT/etc/default/locale"

echo "I: STRATA customize: installer"
# The installer gives an installed system the GRUB package for its firmware
# (BIOS, 64- or 32-bit UEFI), so kernel updates keep the boot menu current.
# The three conflict with each other, so they travel as files.
pool=/usr/share/strata/install-pool
mkdir -p "$ROOT$pool"
# mmdebstrap runs apt from the build host; its configuration (the image's
# sources, lists and proxy) is in MMDEBSTRAP_APT_CONFIG. This runs before the
# sources are rewritten for the installed system, while they still match the
# downloaded package lists.
(cd "$ROOT$pool" && APT_CONFIG=$MMDEBSTRAP_APT_CONFIG apt-get download -q grub-pc grub-efi-amd64 grub-efi-ia32 >/dev/null)
ls "$ROOT$pool"/grub-pc_*.deb "$ROOT$pool"/grub-efi-amd64_*.deb >/dev/null
# The live user changes the system without a password through
# live-config's own polkit rule (sudo_on_live.rules, written at boot, not part
# of the image), like its sudo rule.

echo "I: STRATA customize: apt sources for the installed system"
rm -f "$ROOT/etc/apt/sources.list"
cat > "$ROOT/etc/apt/sources.list.d/debian.sources" <<EOF
Types: deb
URIs: $TARGET_MIRROR
Suites: $SUITE $SUITE-updates
Components: $STRATA_COMPONENTS
Signed-By: /usr/share/keyrings/debian-archive-keyring.pgp

Types: deb
URIs: $TARGET_SECURITY
Suites: $SUITE-security
Components: $STRATA_COMPONENTS
Signed-By: /usr/share/keyrings/debian-archive-keyring.pgp
EOF
# mmdebstrap stores the build-time apt/dpkg options in the image; the useful
# dpkg ones are shipped by strata-base, the rest only apply to the build.
rm -f "$ROOT/etc/apt/apt.conf.d/99mmdebstrap" "$ROOT/etc/dpkg/dpkg.cfg.d/99mmdebstrap"
rm -f "$ROOT/etc/apt/sources.list.d/strata-local.list"

echo "I: STRATA customize: services"
# Package maintainer scripts enable their own services; here we only make
# sure of the ones STRATA depends on and switch off what it does not want.
in_root systemctl enable dbus-broker.service strata-hwtune.service \
	strata-boot-complete.service strata-prefetch.service earlyoom.service \
	connman.service tlp.service >/dev/null 2>&1
in_root systemctl --global enable dbus-broker.service >/dev/null 2>&1
# udisks2 stays D-Bus-activated: the shell calls it when a drive is first
# opened, so a session without USB sticks saves its ~14 MB (docs/APPS.md §4).
for unit in apt-daily.timer apt-daily-upgrade.timer e2scrub_all.timer fstrim.timer \
	    man-db.timer systemd-timesyncd.service connman-wait-online.service udisks2.service; do
	in_root systemctl disable "$unit" >/dev/null 2>&1 || true
done
# Boot to the greetd login screen ("strata.text" on the kernel command line
# keeps the text console: greetd.service is conditional on its absence).
in_root systemctl enable greetd.service >/dev/null 2>&1
in_root systemctl set-default graphical.target >/dev/null
# The live system logs in its user straight away; the installer (Phase 5)
# removes this section so installed systems show the login screen.
cat >> "$ROOT/etc/greetd/strata.toml" <<'EOF'

# Live system only: log in the live user without a password prompt.
[initial_session]
command = "strata-session"
user = "strata"
EOF

echo "I: STRATA customize: initramfs (lz4, live-boot)"
in_root update-initramfs -u -k all >/dev/null

# The AppStream cache of installed programs (Settings › Software) records
# the times of the files it was built from; with those clamped to
# SOURCE_DATE_EPOCH, as mksquashfs stores them, it is the same every build.
if [ -x "$ROOT/usr/bin/appstreamcli" ]; then
	echo "I: STRATA customize: AppStream cache"
	for d in usr/share/metainfo usr/share/swcatalog var/cache/swcatalog; do
		[ -d "$ROOT/$d" ] && find "$ROOT/$d" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
	done
	in_root appstreamcli refresh-cache --force >/dev/null
fi

echo "I: STRATA customize: clean-up for a reproducible, private image"
in_root apt-get clean
# Package indexes are large and dated; apt fetches fresh ones. Keep lists/partial,
# which belongs to the apt package.
find "$ROOT/var/lib/apt/lists" -mindepth 1 -maxdepth 1 ! -name partial ! -name lock -exec rm -rf {} +
rm -f "$ROOT"/var/cache/apt/*.bin
rm -rf "$ROOT"/tmp/* "$ROOT"/var/tmp/*
find "$ROOT/var/log" -type f -delete
rm -f "$ROOT"/var/cache/ldconfig/aux-cache "$ROOT"/var/lib/dbus/machine-id
rm -f "$ROOT"/etc/{passwd,group,shadow,gshadow,subuid,subgid}-
rm -f "$ROOT"/var/lib/dpkg/*-old "$ROOT"/var/cache/debconf/*-old
rm -f "$ROOT"/var/lib/systemd/random-seed "$ROOT"/var/lib/systemd/credential.secret
# An empty machine-id: systemd creates a fresh one on every boot of the live
# image, and the installer writes a permanent one.
: > "$ROOT/etc/machine-id"
# The live image has no learned prefetch list; installed systems learn on first boot.
rm -f "$ROOT/var/lib/strata-prefetch/boot.list"

# Mark /etc and /var as up to date with /usr. Without these stamps systemd treats
# every live boot as the first boot after an update (ConditionNeedsUpdate=) and
# re-runs ldconfig, hwdb and journal-catalog updates: seconds of disk I/O.
# mksquashfs -reproducible stores every file time as SOURCE_DATE_EPOCH, so
# /usr and the stamps all carry that time ("newer than" is then false).
touch -d "@$SOURCE_DATE_EPOCH" "$ROOT/usr"
for d in etc var; do
	printf 'TIMESTAMP_NSEC=%s000000000\n' "$SOURCE_DATE_EPOCH" > "$ROOT/$d/.updated"
	touch -d "@$SOURCE_DATE_EPOCH" "$ROOT/$d/.updated"
done
