#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Updates of STRATA's own packages, end to end (docs/UPDATES.md), on an ISO's
# root filesystem:
#
#   sudo [KEEP=1] tests/updates-test.sh [ISO]      (KEEP=1 keeps the work files)
#
# 1. a throwaway signing key; STRATA's packages built as the next version
#    (VERSION+test1) with an update source on a local web server;
# 2. publish-repo.sh signs them; it must refuse a key the images do not trust;
# 3. a fake "nano" version 99 is added to the repository and re-signed, as if
#    the repository were broken into;
# 4. in the ISO's root filesystem: the keyring package installs, apt verifies
#    the repository, a tampered index is refused, every STRATA package is
#    offered as an update, the fake nano never is, and the upgrade installs;
# 5. if Debian's mirror is reachable: unattended-upgrades (automatic security
#    updates) would install STRATA's updates too.
#
# Needs root (chroot), python3, gpg, xorriso, unsquashfs. About 10 minutes.
set -uo pipefail
cd "$(dirname "$0")/.."
ISO=${1:-$(ls -t build/out/strata-*-amd64-standard.iso 2>/dev/null | head -n 1)}
[ -f "$ISO" ] || { echo "updates-test: no ISO (build/build-iso.sh)" >&2; exit 2; }

PORT=8765
URL=http://127.0.0.1:$PORT
W=$(mktemp -d "${TMPDIR:-/tmp}/strata-updates.XXXXXX")
R=$W/root
fails=0
check() { # NAME COMMAND...
	local name=$1; shift
	if "$@" >> "$W/checks.log" 2>&1; then echo "PASS  $name"; else echo "FAIL  $name"; fails=$((fails + 1)); fi
}
in_root() { chroot "$R" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin LC_ALL=C.UTF-8 DEBIAN_FRONTEND=noninteractive "$@"; }
cleanup() {
	[ -n "${server:-}" ] && kill "$server" 2>/dev/null
	mountpoint -q "$R/dev" && umount "$R/dev"
	mountpoint -q "$R/proc" && umount "$R/proc"
	if [ "${KEEP:-0}" = 1 ]; then echo "kept: $W"; else rm -rf "${W:?}"; fi
}
trap cleanup EXIT

version=$(sed -n 's/^STRATA_VERSION="\(.*\)"/\1/p' build/config/build.conf)
next="$version+test1"

# 1. key and packages
export GNUPGHOME=$W/gnupg
mkdir -m 700 "$GNUPGHOME"
gpg --batch --quiet --passphrase '' --quick-gen-key "STRATA test <test@strata.invalid>" ed25519 sign never 2>/dev/null
fpr=$(gpg --batch --with-colons --list-secret-keys | awk -F: '$1 == "fpr" { print $10; exit }')
gpg --batch --armor --export "$fpr" > "$W/key.asc"
export STRATA_REPO_KEY=$W/key.asc
echo "building STRATA's packages as $next ..."
if ! STRATA_VERSION=$next STRATA_REPO_URL=$URL packaging/build-debs.sh --out "$W/out" > "$W/build.log" 2>&1; then
	tail -n 20 "$W/build.log"; echo "FAILED: package build"; exit 1
fi

# 2. signed repository; a key the images do not trust is refused
check "repository signed with the trusted key" \
	env STRATA_VERSION="$next" STRATA_REPO_URL="$URL" packaging/publish-repo.sh --key "$fpr" --from "$W/out" --out "$W/site"
gpg --batch --quiet --passphrase '' --quick-gen-key "other <other@strata.invalid>" ed25519 sign never 2>/dev/null
other=$(gpg --batch --with-colons --list-secret-keys | awk -F: '$1 == "fpr" { print $10 }' | grep -v "$fpr" | head -n 1)
check "an untrusted key is refused" \
	sh -c '! packaging/publish-repo.sh --key "$1" --from "$2" --out "$3"' sh "$other" "$W/out" "$W/site-other"

# 3. a non-STRATA package in the repository, properly signed
mkdir -p "$W/fake/DEBIAN"
printf 'Package: nano\nVersion: 99\nArchitecture: all\nMaintainer: test <test@strata.invalid>\nDescription: not a STRATA package\n' \
	> "$W/fake/DEBIAN/control"
dpkg-deb --root-owner-group --build "$W/fake" "$W/site/pool/main/nano_99_all.deb" >/dev/null
(
	cd "$W/site" || exit 1
	apt-ftparchive --arch amd64 packages pool/main > dists/trixie/main/binary-amd64/Packages
	xz -9kf dists/trixie/main/binary-amd64/Packages
	sed -n '1,/^MD5Sum:/p' dists/trixie/Release | sed '$d' > "$W/fields"
	{ cat "$W/fields"; apt-ftparchive release dists/trixie | sed -n '/^MD5Sum:/,$p'; } > "$W/Release"
	mv "$W/Release" dists/trixie/Release
	gpg --batch --yes -u "$fpr" --clearsign -o dists/trixie/InRelease dists/trixie/Release
) || { echo "FAILED: fake package"; exit 1; }

# 4. the ISO's root filesystem
xorriso -osirrox on -indev "$ISO" -extract /live/filesystem.squashfs "$W/fs.sq" >/dev/null 2>&1 &&
	unsquashfs -q -no-progress -d "$R" "$W/fs.sq" >/dev/null 2>&1 || { echo "FAILED: unpacking $ISO"; exit 1; }
rm -f "$W/fs.sq"
mount -t proc proc "$R/proc"
mount --bind /dev "$R/dev"
(cd "$W/site" && exec python3 -m http.server "$PORT" --bind 127.0.0.1) > "$W/http.log" 2>&1 &
server=$!
sleep 1
# Debian's sources are set aside for now: this checks STRATA's source alone.
mv "$R/etc/apt/sources.list.d/debian.sources" "$W/debian.sources"
cp "$W/out/repo-amd64/strata-archive-keyring_${next}_all.deb" "$R/tmp/"

# (grep without -q after tee: with pipefail, grep -q stopping early fails tee)
apt_clean_update() { ! in_root apt-get update 2>&1 | tee -a "$W/checks.log" | grep -E '^(E|W):' >/dev/null; }
tampered_refused() {
	cp "$W/site/dists/trixie/InRelease" "$W/InRelease.good"
	sed -i 's/^Date: .*/Date: Thu, 01 Jan 1970 00:00:00 UTC/' "$W/site/dists/trixie/InRelease"
	in_root apt-get update 2>&1 | tee -a "$W/checks.log" | grep -E 'manipulated|BADSIG|verification failed' >/dev/null
	local r=$?
	cp "$W/InRelease.good" "$W/site/dists/trixie/InRelease"
	return $r
}
all_offered() {
	local up n
	up=$(in_root apt list --upgradable 2>/dev/null | grep -c "^strata-.*$next")
	# Installed STRATA packages not yet at the new version.
	n=$(in_root dpkg-query -W -f='${Package} ${Version}\n' 'strata-*' | grep -vc " $next\$")
	echo "upgradable $up of $n"
	[ "$up" -gt 0 ] && [ "$up" -eq "$n" ]
}
fake_pinned() { in_root apt-cache policy nano | grep -E '^ +99 -1$' >/dev/null; }
upgrade_installs() {
	# STRATA's packages only: Debian's pending updates are not this test's.
	in_root sh -c 'apt-get -y -o Dpkg::Options::=--force-confold install --only-upgrade $(dpkg-query -W -f="\${Package} " "strata-*")' &&
		[ "$(in_root dpkg-query -W -f='${Version}' strata-wm)" = "$next" ]
}
nano_from_debian() { [ "$(in_root dpkg-query -W -f='${Version}' nano)" != 99 ]; }
unattended_picks_strata() {
	in_root unattended-upgrade --dry-run --debug 2>&1 | tee -a "$W/checks.log" |
		grep '^Packages that will be upgraded:' | grep ' strata-wm' >/dev/null
}

units_verify() {
	in_root systemd-analyze verify /usr/lib/systemd/system/strata-update.service /usr/lib/systemd/system/strata-update.timer &&
	mkdir -p -m 700 "$R/run/user/0"
	in_root env XDG_RUNTIME_DIR=/run/user/0 systemd-analyze --user verify /usr/lib/systemd/user/strata-update-notify.service \
		/usr/lib/systemd/user/strata-update-notify.path /usr/lib/systemd/user/strata-update-notify-login.service \
		/usr/lib/systemd/user/strata-update-notify-login.path
}
counted() { # yes|no: does the count file list STRATA's packages?
	local f=$R/var/lib/strata/updates-available
	[ -r "$f" ] || return 1
	cat "$f"
	if [ "$1" = yes ]; then grep -qx strata-wm "$f"; else ! grep -q '^strata-' "$f"; fi
}
weekly_only() {
	local stamp=$R/var/lib/strata/updates-available.checked
	in_root /usr/lib/strata/strata-update-check && [ -e "$stamp" ] || return 1
	touch -d '2 days ago' "$stamp"
	in_root /usr/lib/strata/strata-update-check
	# Not refreshed again within the week: the stamp keeps its age.
	[ -n "$(find "$stamp" -mmin +2000)" ]
}

# strata-base first: it brings the update check and apt's hook.
cp "$W/out/repo-amd64/strata-base_${next}_all.deb" "$R/tmp/"
check "the new strata-base installs" in_root dpkg -i "/tmp/strata-base_${next}_all.deb"
check "update units verify" units_verify
check "strata-archive-keyring installs" in_root dpkg -i "/tmp/strata-archive-keyring_${next}_all.deb"
check "apt verifies the signed repository" apt_clean_update
check "the waiting STRATA updates are counted" counted yes
check "a tampered index is refused" tampered_refused
in_root apt-get update >> "$W/checks.log" 2>&1
check "every STRATA package is offered as an update" all_offered
check "the repository's nano is never a candidate" fake_pinned

# 5. automatic updates, when Debian's mirror can be reached (through the
# host's HTTPS proxy and its CA, if it has them)
mv "$W/debian.sources" "$R/etc/apt/sources.list.d/debian.sources"
cp /etc/resolv.conf "$R/etc/resolv.conf" 2>/dev/null
proxy=${https_proxy:-${HTTPS_PROXY:-}}
if [ -n "$proxy" ]; then
	printf 'Acquire::https::Proxy "%s";\n' "$proxy" > "$R/etc/apt/apt.conf.d/00strata-test-proxy"
	ca=${SSL_CERT_FILE:-${CURL_CA_BUNDLE:-}}
	if [ -n "$ca" ] && [ -r "$ca" ]; then
		install -m 0644 "$ca" "$R/etc/strata-test-ca.crt"
		echo 'Acquire::https::CAInfo "/etc/strata-test-ca.crt";' >> "$R/etc/apt/apt.conf.d/00strata-test-proxy"
	fi
fi
if in_root apt-get update >> "$W/checks.log" 2>&1 &&
	in_root apt-get -y install --no-install-recommends unattended-upgrades >> "$W/checks.log" 2>&1; then
	check "automatic updates would install STRATA's updates" unattended_picks_strata
else
	echo "SKIP  automatic updates: Debian's mirror is not reachable from here"
fi

check "the upgrade installs" upgrade_installs
check "nano is still Debian's" nano_from_debian
check "after the upgrade, no STRATA update is counted" counted no
check "the weekly check refreshes once a week" weekly_only

echo
if [ "$fails" -eq 0 ]; then echo "ALL CHECKS PASSED"; else echo "FAILED: $fails checks; the end of the log:"; tail -n 30 "$W/checks.log"; exit 1; fi
