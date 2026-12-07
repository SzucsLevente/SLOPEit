# SPDX-License-Identifier: GPL-3.0-or-later
# Shared helpers for STRATA build scripts. Source it; do not execute it.
# shellcheck shell=bash

STRATA_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
export STRATA_ROOT

if [ -t 2 ]; then
	_c_info=$'\e[36m' _c_warn=$'\e[33m' _c_err=$'\e[31m' _c_off=$'\e[0m'
else
	_c_info='' _c_warn='' _c_err='' _c_off=''
fi

log()  { printf '%s==>%s %s\n' "$_c_info" "$_c_off" "$*" >&2; }
warn() { printf '%sWARNING:%s %s\n' "$_c_warn" "$_c_off" "$*" >&2; }
die()  { printf '%sERROR:%s %s\n' "$_c_err" "$_c_off" "$*" >&2; exit 1; }

# need_cmd CMD [PACKAGE]: fail early with the Debian package that provides CMD.
need_cmd() {
	command -v "$1" >/dev/null 2>&1 || die "'$1' not found; install the '${2:-$1}' package"
}

# Load build/config/build.conf without overriding variables already set in the
# environment (so `ARCH=i386 build-iso.sh` works as expected).
load_conf() {
	local conf=$STRATA_ROOT/build/config/build.conf line key
	[ -r "$conf" ] || die "missing $conf"
	while IFS= read -r line || [ -n "$line" ]; do
		case "$line" in ''|'#'*) continue ;; esac
		key=${line%%=*}
		[ -n "${!key+x}" ] && continue
		eval "$line"
	done < "$conf"
}

# SOURCE_DATE_EPOCH: all timestamps in packages, squashfs and ISO are clamped
# to this value so identical inputs give identical outputs.
init_epoch() {
	if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
		SOURCE_DATE_EPOCH=$(git -C "$STRATA_ROOT" log -1 --format=%ct 2>/dev/null || true)
		[ -n "$SOURCE_DATE_EPOCH" ] || SOURCE_DATE_EPOCH=$(date +%s)
	fi
	export SOURCE_DATE_EPOCH
}

# read_list FILE ARCH: print package names from a package list, honouring
# "# comments" and "[arch]" / "[!arch]" qualifiers.
read_list() {
	local file=$1 arch=$2 line pkg qual
	while IFS= read -r line || [ -n "$line" ]; do
		line=${line%%#*}
		# shellcheck disable=SC2086
		set -- $line
		[ $# -eq 0 ] && continue
		pkg=$1 qual=${2:-}
		case "$qual" in
			'') ;;
			"[!$arch]") continue ;;
			'[!'*']') ;;
			"[$arch]") ;;
			'['*']') continue ;;
			*) die "$file: cannot parse line: $line" ;;
		esac
		printf '%s\n' "$pkg"
	done < "$file"
}

human_size() {
	local b=$1
	awk -v b="$b" 'BEGIN { split("B KiB MiB GiB", u); i = 1; while (b >= 1024 && i < 4) { b /= 1024; i++ } printf "%.1f %s", b, u[i] }'
}
