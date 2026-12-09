#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Reproducibility check: build STRATA's packages and the ISO twice from the
# same tree, snapshot and SOURCE_DATE_EPOCH, in separate directories, and
# compare. Identical inputs should give byte-identical packages and images
# (ARCHITECTURE.md §10). When something differs, the two root filesystems are
# unpacked and the differing files listed (with diffoscope, if installed).
#
#   sudo tests/reproducible.sh [--keep]
#
# Report: tests/out/reproducible.txt. Needs about 8 GB of free disk.
set -uo pipefail
cd "$(dirname "$0")/.."

KEEP=0
[ "${1:-}" = --keep ] && KEEP=1
W=build/work/repro
OUT=tests/out/reproducible.txt
mkdir -p tests/out "$W"
rm -rf "$W"/a "$W"/b
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git log -1 --format=%ct)}
: > "$OUT"
say() { printf '%s\n' "$*" | tee -a "$OUT"; }

say "Reproducibility check, commit $(git rev-parse --short HEAD), SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH"
for run in a b; do
	say "build $run ..."
	if ! build/build-iso.sh --out "$W/$run/out" --work "$W/$run/work" > "$W/$run.log" 2>&1; then
		say "build $run FAILED (see $W/$run.log)"
		exit 1
	fi
done

fail=0
say ""
say "packages:"
for deb in "$W"/a/out/repo-amd64/*.deb; do
	n=${deb##*/}
	if cmp -s "$deb" "$W/b/out/repo-amd64/$n"; then
		say "  same     $n"
	else
		say "  DIFFERS  $n"
		fail=1
	fi
done
iso_a=$(ls "$W"/a/out/*.iso) iso_b=$(ls "$W"/b/out/*.iso)
say ""
say "image: $(sha256sum "$iso_a" | cut -c1-16)… vs $(sha256sum "$iso_b" | cut -c1-16)…"
if cmp -s "$iso_a" "$iso_b"; then
	say "  the two ISO images are byte-identical"
else
	say "  the ISO images DIFFER; comparing their contents"
	fail=1
	for run in a b; do
		xorriso -osirrox on -indev "$W/$run/out/"*.iso -extract / "$W/$run/iso" >/dev/null 2>&1
		unsquashfs -q -no-progress -d "$W/$run/root" "$W/$run/iso/live/filesystem.squashfs" >/dev/null 2>&1
	done
	say "  files outside the root filesystem that differ:"
	diff -rq "$W/a/iso" "$W/b/iso" 2>&1 | grep -v filesystem.squashfs | sed "s|$W/||g; s/^/    /" | head -n 20 | tee -a "$OUT"
	say "  files inside the root filesystem that differ (first 40):"
	diff -rq --no-dereference "$W/a/root" "$W/b/root" 2>&1 | sed "s|$W/||g; s/^/    /" | head -n 40 | tee -a "$OUT"
	if command -v diffoscope >/dev/null; then
		diffoscope --text "$W/diffoscope.txt" "$iso_a" "$iso_b" >/dev/null 2>&1
		say "  diffoscope report: $W/diffoscope.txt"
	fi
fi
[ "$KEEP" = 1 ] || rm -rf "$W"/a/root "$W"/b/root "$W"/a/iso "$W"/b/iso "$W"/a/work "$W"/b/work
say ""
[ $fail -eq 0 ] && say "RESULT: reproducible" || say "RESULT: not reproducible (see above)"
exit $fail
