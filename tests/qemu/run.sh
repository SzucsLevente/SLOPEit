#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Boot a STRATA ISO interactively in QEMU, emulating an old PC with no GPU
# acceleration (plain VGA frame buffer, no virgl, no 3D).
#
#   tests/qemu/run.sh ISO [--mem 1024|2048] [--uefi] [--cpu core2duo|n270|...]
#                         [--disk 20G] [--vnc] [--no-kvm]
#
# Defaults: 2048 MiB, 2 cores, Core 2 Duo CPU model, BIOS (SeaBIOS), i440FX
# chipset, e1000 network card, KVM if available. --vnc serves the display on
# localhost:5900 instead of opening a window (for headless hosts).
set -euo pipefail

[ $# -ge 1 ] || { sed -n '3,12p' "$0"; exit 2; }
ISO=$1; shift
MEM=2048 CPU=core2duo UEFI=0 DISK="" DISPLAY_OPT=(-display gtk) KVM=1
while [ $# -gt 0 ]; do
	case "$1" in
		--mem) MEM=$2; shift 2 ;;
		--cpu) CPU=$2; shift 2 ;;
		--uefi) UEFI=1; shift ;;
		--disk) DISK=$2; shift 2 ;;
		--vnc) DISPLAY_OPT=(-display none -vnc 127.0.0.1:0); shift ;;
		--no-kvm) KVM=0; shift ;;
		*) echo "unknown option: $1" >&2; exit 2 ;;
	esac
done

QEMU=qemu-system-x86_64
[ "$CPU" = n270 ] && QEMU=qemu-system-i386
accel=tcg,thread=multi
[ "$KVM" = 1 ] && [ -w /dev/kvm ] && accel=kvm

# shellcheck disable=SC2054  # commas belong to QEMU option values
args=(-machine pc -accel "$accel" -cpu "$CPU" -smp 2 -m "$MEM"
      -drive "file=$ISO,media=cdrom,readonly=on,if=ide,index=0" -boot d
      -vga std "${DISPLAY_OPT[@]}" -nic user,model=e1000
      -audiodev none,id=snd0 -device intel-hda -device hda-duplex,audiodev=snd0
      -usb -device usb-tablet)

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
if [ -n "$DISK" ]; then
	qemu-img create -q -f qcow2 "$tmp/disk.qcow2" "$DISK"
	args+=(-drive "file=$tmp/disk.qcow2,if=ide,index=1")
fi
if [ "$UEFI" = 1 ]; then
	code=/usr/share/OVMF/OVMF_CODE_4M.fd vars=/usr/share/OVMF/OVMF_VARS_4M.fd
	[ -r "$code" ] || { echo "OVMF not found: install the ovmf package" >&2; exit 1; }
	cp "$vars" "$tmp/vars.fd"
	args+=(-drive "if=pflash,format=raw,readonly=on,file=$code" -drive "if=pflash,format=raw,file=$tmp/vars.fd")
fi

echo "$QEMU ${args[*]}"
"$QEMU" "${args[@]}"
