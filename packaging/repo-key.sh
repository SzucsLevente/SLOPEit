#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Create the signing key for STRATA's package repository (docs/UPDATES.md).
# Run it once, on your own computer, not on a shared or cloud machine:
#
#   packaging/repo-key.sh [SECRET-KEY-FILE]
#
# It writes
#   packaging/keys/strata-archive-keyring.asc   the public key: commit it; every
#                                               image built afterwards trusts it
#   SECRET-KEY-FILE (default: ./strata-repo-signing-key.asc, mode 600)
#                                               the secret key: store it as the
#                                               GitHub Actions secret
#                                               STRATA_REPO_SIGNING_KEY, keep an
#                                               offline backup, then delete it
#
# The key is Ed25519, for signing only, without a passphrase (the publishing
# workflow signs unattended) and without an expiry date: machines that have not
# updated for years must still accept the next update. Replacing the key later
# means shipping the new public key in a strata-archive-keyring update signed
# with the old one.
set -euo pipefail
cd "$(dirname "$0")/.."

PUB=packaging/keys/strata-archive-keyring.asc
SECRET=${1:-strata-repo-signing-key.asc}
command -v gpg >/dev/null || { echo "repo-key: gpg is needed (package gnupg)" >&2; exit 1; }
if [ -s "$PUB" ]; then
	echo "repo-key: $PUB exists already; images trust that key." >&2
	echo "          Delete it first only if you mean to replace the key." >&2
	exit 1
fi
[ -e "$SECRET" ] && { echo "repo-key: $SECRET exists; not overwriting it" >&2; exit 1; }

home=$(mktemp -d)
trap 'rm -rf "$home"' EXIT
export GNUPGHOME=$home
gpg --batch --quiet --passphrase '' \
	--quick-gen-key "STRATA package repository <noreply@strata.invalid>" ed25519 sign never
fpr=$(gpg --batch --with-colons --list-secret-keys | awk -F: '$1 == "fpr" { print $10; exit }')

mkdir -p "$(dirname "$PUB")"
gpg --batch --armor --export "$fpr" > "$PUB"
(umask 077 && gpg --batch --armor --export-secret-keys "$fpr" > "$SECRET")

cat <<EOF
Created the repository signing key $fpr.

  public key:  $PUB
               commit and push it; images built from then on trust this key
  secret key:  $SECRET
               1. GitHub: Settings > Secrets and variables > Actions >
                  New repository secret, name STRATA_REPO_SIGNING_KEY, value:
                  the whole content of the file
               2. keep a copy offline (USB stick in a drawer); whoever has it
                  can publish updates every STRATA machine installs
               3. delete this file
EOF
