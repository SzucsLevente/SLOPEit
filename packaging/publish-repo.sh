#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Turn STRATA's built packages (build/out/repo-ARCH/, from build-debs.sh) into a
# signed apt repository that installed systems update from (docs/UPDATES.md):
#
#   packaging/publish-repo.sh --key FINGERPRINT [--out DIR] [--from DIR]
#
#   DIR/pool/main/*.deb
#   DIR/dists/SUITE/main/binary-ARCH/Packages(.xz)
#   DIR/dists/SUITE/{Release,InRelease,Release.gpg}
#   DIR/strata-archive-keyring.asc        the public key, for manual setup
#
# The secret key must be in gpg's keyring (GNUPGHOME) without a passphrase, or
# with gpg-agent able to ask for it. It must belong to the public key in
# packaging/keys/strata-archive-keyring.asc, which the images trust: the script
# refuses to sign with any other key (STRATA_REPO_KEY names another public
# key file, for tests). Defaults: --from build/out, --out build/out/apt-repo.
set -euo pipefail

# shellcheck source=build/lib/common.sh
. "$(dirname "$0")/../build/lib/common.sh"
load_conf

KEY="" FROM="" DEST=""
while [ $# -gt 0 ]; do
	case "$1" in
		--key) KEY=$2; shift 2 ;;
		--out) DEST=$2; shift 2 ;;
		--from) FROM=$2; shift 2 ;;
		-h|--help) sed -n '3,18p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) die "unknown option: $1" ;;
	esac
done
[ -n "$KEY" ] || die "--key FINGERPRINT is required (gpg --list-secret-keys)"
FROM=${FROM:-$STRATA_ROOT/$OUT_DIR}
DEST=${DEST:-$STRATA_ROOT/$OUT_DIR/apt-repo}
need_cmd gpg gnupg
need_cmd apt-ftparchive apt-utils
need_cmd xz xz-utils

PUBKEY=${STRATA_REPO_KEY:-$STRATA_ROOT/packaging/keys/strata-archive-keyring.asc}
[ -s "$PUBKEY" ] || die "no $PUBKEY: create the key first (packaging/repo-key.sh)"

# The signing key must be the one the images trust.
fpr_of() { gpg --batch --with-colons --import-options show-only --import "$1" 2>/dev/null | awk -F: '$1 == "fpr" { print $10; exit }'; }
trusted=$(fpr_of "$PUBKEY")
signing=$(gpg --batch --with-colons --list-secret-keys "$KEY" 2>/dev/null | awk -F: '$1 == "fpr" { print $10; exit }')
[ -n "$signing" ] || die "no secret key $KEY in gpg's keyring"
[ "$signing" = "$trusted" ] || die "secret key $signing is not the trusted key $trusted (packaging/keys/strata-archive-keyring.asc)"

archs=()
for d in "$FROM"/repo-*; do
	[ -d "$d" ] && compgen -G "$d/*.deb" >/dev/null && archs+=("${d##*/repo-}")
done
[ ${#archs[@]} -gt 0 ] || die "no packages in $FROM/repo-*/ (run packaging/build-debs.sh)"

rm -rf "$DEST"
mkdir -p "$DEST/pool/main"
for a in "${archs[@]}"; do
	for deb in "$FROM/repo-$a"/strata-*.deb; do
		n=${deb##*/}
		# Architecture-independent packages are built for every architecture;
		# they must be the same package.
		if [ -e "$DEST/pool/main/$n" ]; then
			cmp -s "$deb" "$DEST/pool/main/$n" || die "$n differs between architectures"
		else
			cp "$deb" "$DEST/pool/main/"
		fi
	done
done

dist=$DEST/dists/$SUITE
for a in "${archs[@]}"; do
	b=$dist/main/binary-$a
	mkdir -p "$b"
	# Filename: fields are relative to the repository root.
	(cd "$DEST" && apt-ftparchive --arch "$a" packages pool/main) > "$b/Packages"
	xz -9kf "$b/Packages"
	printf 'Archive: %s\nComponent: main\nOrigin: %s\nLabel: %s\nArchitecture: %s\n' \
		"$SUITE" "$STRATA_NAME" "$STRATA_NAME" "$a" > "$b/Release"
done

apt-ftparchive \
	-o APT::FTPArchive::Release::Origin="$STRATA_NAME" \
	-o APT::FTPArchive::Release::Label="$STRATA_NAME" \
	-o APT::FTPArchive::Release::Suite="$SUITE" \
	-o APT::FTPArchive::Release::Codename="$SUITE" \
	-o APT::FTPArchive::Release::Architectures="${archs[*]}" \
	-o APT::FTPArchive::Release::Components=main \
	-o APT::FTPArchive::Release::Description="$STRATA_NAME $STRATA_VERSION packages for Debian $SUITE" \
	release "$dist" > "$dist/Release.tmp"
mv "$dist/Release.tmp" "$dist/Release"
gpg --batch --yes --local-user "$signing" --digest-algo SHA512 --clearsign -o "$dist/InRelease" "$dist/Release"
gpg --batch --yes --local-user "$signing" --digest-algo SHA512 --armor --detach-sign -o "$dist/Release.gpg" "$dist/Release"

cp "$PUBKEY" "$DEST/strata-archive-keyring.asc"
# Served as plain files (GitHub Pages would otherwise run Jekyll over them).
: > "$DEST/.nojekyll"
host=$(printf '%s\n' "${STRATA_REPO_URL:-}" | sed -E 's|^[a-z]+://([^/:]+).*|\1|')
cat > "$DEST/index.html" <<EOF
<!DOCTYPE html>
<html lang="en"><meta charset="utf-8"><title>$STRATA_NAME package repository</title>
<h1>$STRATA_NAME package repository</h1>
<p>Updates for $STRATA_NAME's own packages ($(ls "$DEST/pool/main" | sed 's/_.*//' | sort -u | paste -sd' ' -)),
version $STRATA_VERSION, for Debian $SUITE (${archs[*]}). $STRATA_NAME installs set this up themselves
(package strata-archive-keyring).</p>
<p>Signing key: <a href="strata-archive-keyring.asc">strata-archive-keyring.asc</a>, fingerprint <code>$trusted</code>.</p>
<p>Host: <code>${host:-unknown}</code>.</p>
</html>
EOF
log "signed repository for ${archs[*]} in $DEST (key $trusted)"
