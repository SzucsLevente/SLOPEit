#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run every STRATA test and write one summary (docs/TESTING.md explains each):
#
#   tests/run-all.sh [--iso FILE] [--headless-only] [--only NAME,NAME...] [--list]
#
# Headless suites run in the Debian 13 builder (build/builder/builder.sh):
# compositor, two screens, shell, shell under AddressSanitizer, Settings and
# installer, Settings under AddressSanitizer. QEMU tests boot the ISO with no
# GPU acceleration: live desktop at 1 GB (BIOS) and 2 GB (UEFI) with
# strata-bench inside, installs (BIOS with the polkit agent, UEFI with LUKS,
# next to an existing partition, from a throttled "2008 hard disk" with
# strata-bench in the installed desktop) and the programs at 1 GB.
#
# Logs: tests/out/run-all/NAME.log; summary: tests/out/run-all/summary.md.
# Without KVM a full run takes several hours.
set -uo pipefail
cd "$(dirname "$0")/.."

ISO="" HEADLESS_ONLY=0 ONLY=""
while [ $# -gt 0 ]; do
	case $1 in
		--iso) ISO=$2; shift 2 ;;
		--headless-only) HEADLESS_ONLY=1; shift ;;
		--only) ONLY=",$2,"; shift 2 ;;
		--list) LIST=1; shift ;;
		-h|--help) sed -n '3,18p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "run-all: unknown option $1" >&2; exit 2 ;;
	esac
done
[ -n "$ISO" ] || ISO=$(ls -t build/out/strata-*-amd64-standard.iso 2>/dev/null | head -n 1)

OUT=tests/out/run-all
mkdir -p "$OUT"
BUILDER=build/builder/builder.sh
results=()

# NAME KIND COMMAND...: KIND is "headless" or "qemu"
steps=(
	"compositor|headless|$BUILDER run /src/tests/compositor/headless-test.sh"
	"multihead|headless|$BUILDER run sh -c 'dbus-run-session -- /src/tests/compositor/multihead-test.sh'"
	"shell|headless|$BUILDER run /src/tests/shell/headless-test.sh"
	"shell-asan|headless|$BUILDER run env SAN=1 /src/tests/shell/headless-test.sh"
	"settings|headless|$BUILDER run /src/tests/settings/headless-test.sh"
	"settings-asan|headless|$BUILDER run env SAN=1 /src/tests/settings/headless-test.sh"
	"boot-bios-1g|qemu|tests/qemu/boot-test.py \"\$ISO\" --mem 1024 --desktop"
	"boot-uefi-2g|qemu|tests/qemu/boot-test.py \"\$ISO\" --mem 2048 --firmware uefi --desktop"
	"install-bios|qemu|tests/qemu/install-test.py \"\$ISO\" --agent"
	"install-uefi-luks|qemu|tests/qemu/install-test.py \"\$ISO\" --firmware uefi --encrypt --mem 2048"
	"install-free|qemu|tests/qemu/install-test.py \"\$ISO\" --mode free"
	"install-hdd-bench|qemu|tests/qemu/install-test.py \"\$ISO\" --hdd --bench"
	"apps-1g|qemu|tests/qemu/apps-test.py \"\$ISO\" --mem 1024 --only foot,settings,pcmanfm,mousepad,ristretto,xarchiver,mpv,qpdfview,falkon"
)

if [ "${LIST:-0}" = 1 ]; then
	for s in "${steps[@]}"; do echo "${s%%|*}"; done
	exit 0
fi

# A suite passed when it says so: the headless scripts end with "ALL CHECKS
# PASSED", the QEMU scripts exit 0 (and print FAILED otherwise).
passed() { # KIND LOG STATUS
	if [ "$1" = headless ]; then grep -q '^ALL CHECKS PASSED' "$2"; else [ "$3" -eq 0 ] && ! grep -q '^FAILED' "$2"; fi
}

total_start=$(date +%s)
for s in "${steps[@]}"; do
	name=${s%%|*} rest=${s#*|} kind=${rest%%|*} cmd=${rest#*|}
	[ -n "$ONLY" ] && [[ $ONLY != *",$name,"* ]] && continue
	[ "$HEADLESS_ONLY" = 1 ] && [ "$kind" = qemu ] && continue
	if [ "$kind" = qemu ] && [ ! -f "$ISO" ]; then
		results+=("$name|skipped|0|no ISO (build/build-iso.sh)"); continue
	fi
	echo "==> $name"
	t0=$(date +%s)
	ISO=$ISO bash -c "$cmd" > "$OUT/$name.log" 2>&1
	status=$?
	dt=$(( $(date +%s) - t0 ))
	retry=""
	# The emulator crashing (not the guest failing) gets one more try with
	# single-threaded TCG; the summary says so.
	if [ "$kind" = qemu ] && ! passed "$kind" "$OUT/$name.log" "$status" && grep -q 'QEMU exited' "$OUT/$name.log"; then
		mv "$OUT/$name.log" "$OUT/$name.crash.log"
		echo "    QEMU crashed; retrying with single-threaded TCG"
		STRATA_QEMU_TCG_THREAD=single ISO=$ISO bash -c "$cmd" > "$OUT/$name.log" 2>&1
		status=$?
		dt=$(( $(date +%s) - t0 ))
		retry="QEMU crashed on the first try (host emulator, $name.crash.log); retried with single-threaded TCG"
	fi
	if passed "$kind" "$OUT/$name.log" "$status"; then res=pass; else res=FAIL; fi
	checks=$(grep -cE '^ *PASS ' "$OUT/$name.log")
	fails=$(grep -E '^ *FAIL |^FAILED' "$OUT/$name.log" | head -n 3 | sed 's/^ *//' | paste -sd';' -)
	# The boot and program suites print measurements, not checks.
	if [ "$checks" -gt 0 ]; then note="$checks checks passed"
	else note=$(grep -m1 -oE 'memory in use[^:]*: [0-9.]+ MiB|desktop idle: [0-9.]+ MiB in use' "$OUT/$name.log")
	fi
	results+=("$name|$res|$dt|${note}${fails:+; $fails}${retry:+; $retry}")
	echo "    $res in ${dt}s"
done

{
	echo "# STRATA test run"
	echo
	echo "- date: $(date -u '+%Y-%m-%d %H:%M UTC')"
	echo "- commit: $(git rev-parse --short HEAD 2>/dev/null)$(git diff --quiet 2>/dev/null || echo ' (with local changes)')"
	echo "- ISO: ${ISO:-none} ($( [ -f "$ISO" ] && du -m "$ISO" | cut -f1 ) MiB)"
	echo "- KVM: $( [ -w /dev/kvm ] && echo yes || echo 'no: QEMU emulates the CPU, times are several times too slow' )"
	echo "- total: $(( ($(date +%s) - total_start) / 60 )) min"
	echo
	echo "| Suite | Result | Time | Notes |"
	echo "|---|---|---|---|"
	for r in "${results[@]}"; do
		IFS='|' read -r n res dt note <<< "$r"
		echo "| $n | $res | $((dt / 60)) min $((dt % 60)) s | $note |"
	done
} > "$OUT/summary.md"
cat "$OUT/summary.md"
! printf '%s\n' "${results[@]}" | grep -q '|FAIL|'
