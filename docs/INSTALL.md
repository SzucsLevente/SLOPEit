# Installing STRATA (Phase 5)

The installer puts the running live system onto a disk. It is two programs:
`strata-install`, the window (GTK 3, runs as the live user), and
`strata-install-backend`, which does the disk work as root through pkexec
(polkit action `org.strata.install`). The backend also works on its own, for
scripted installs and for the QEMU test.

## 1. What it supports (ARCHITECTURE.md T10)

| | Supported |
|---|---|
| Where | the whole disk (erased), the largest free space on a disk, or one existing partition (erased) |
| Firmware | BIOS (MBR below 2 TiB, GPT with a BIOS boot partition above), UEFI 64-bit, UEFI 32-bit (Atom tablets and netbooks) |
| Encryption | LUKS2 with PBKDF2 for the root file system, with a separate unencrypted `/boot` (whole disk or free space) |
| Dual boot | free space or a spare partition next to Windows or another Linux; the existing EFI system partition is reused; GRUB lists the other systems (os-prober) |
| Hibernation | optional swap file as large as the memory, with `resume=` and `resume_offset=` set |
| Not supported | shrinking partitions (the window explains how to make free space first), RAID/LVM layouts, Secure Boot (see §7) |

**Why MBR for BIOS machines.** Several 2008-era BIOSes refuse to boot a
disk with a GPT protective MBR, or need the partition marked active. MBR
avoids that for every disk such a machine can use (below 2 TiB).

**Why PBKDF2 and not Argon2.** LUKS2's default, Argon2id, sizes its memory
use to the machine that formats the disk; unlocking then needs up to 1 GB
in the initramfs, more than many target machines have free at that point.
PBKDF2 with a 2-second iteration time is the standard alternative.

## 2. The window

| Step | Asks |
|---|---|
| 1 WELCOME | what happens and what is needed (12 GB, 20 GB comfortable; charger on laptops) |
| 2 KEYBOARD | layout and variant; the live session switches at once, so the test field shows the real layout |
| 3 DISK | disk (the live medium is never offered); erase / free space / replace a partition; encryption with passphrase; hibernation |
| 4 YOU | name, user name (suggested from the name), password, computer name (suggested), time zone (type a city), start without password |
| 5 CHECK | a plain summary; nothing changes before the box "I have copied everything I need" is ticked and Install pressed |
| 6 INSTALL | progress bar, current step, details; closing the window is refused while it works |
| 7 DONE | restart now, or the error with the log |

## 3. What the backend does

1. Validates every answer (user name, computer name, time zone, layout,
   devices) and reads passwords from standard input.
2. Partitions (`sfdisk`), formats (`mkfs.ext4`, `mkfs.vfat`), sets up LUKS2
   when asked, mounts with `noatime`.
3. Copies the live image (`unsquashfs`, with progress) — about 1.3 GB.
4. Writes `fstab`, `crypttab`, hostname, hosts, time zone, locale, keyboard
   (Debian's `/etc/default/keyboard` and `/etc/strata/strata.conf`, so the
   login screen uses it too), a permanent machine-id.
5. Removes the live parts (live-boot, live-config, user-setup, the installer
   itself) with dpkg; nothing is downloaded. live-config's password-less
   sudo and polkit rules are written at live boot, never into the image.
6. Creates the account (administrator: `sudo` group and desktop groups),
   locks root, and sets or removes greetd's automatic login.
7. Rebuilds the initramfs with `MODULES=dep` (only this machine's drivers).
8. Installs the GRUB package for the firmware (`grub-pc`, `grub-efi-amd64`
   or `grub-efi-ia32`, carried in `/usr/share/strata/install-pool` on the
   live system because they conflict with each other), runs `grub-install`
   (on UEFI also to the removable path `EFI/BOOT/`) and `update-grub`.

**Why install the GRUB package and not only run grub-install.** The package
regenerates the boot menu when kernels update; with only `grub-install` the
first kernel update would leave a menu pointing at a removed kernel.

## 4. Scripted installs

```bash
sudo /usr/lib/strata/strata-install-backend disks
```

```bash
printf 'MODE=erase\nDISK=/dev/sda\nENCRYPT=no\nFULLNAME=Alex Rivera\nLOGIN=alex\nHOSTNAME=alex-pc\nTIMEZONE=Europe/Budapest\nKEYMAP=hu\nAUTOLOGIN=no\n' > answers
```

```bash
printf '%s\n' 'the account password' | sudo /usr/lib/strata/strata-install-backend install answers
```

Answers (`KEY=VALUE`, read, never executed): `MODE` erase|free|partition,
`DISK`, `PART` (partition mode), `ENCRYPT` yes|no (the passphrase is the
second line of standard input), `FULLNAME`, `LOGIN`, `HOSTNAME`, `TIMEZONE`,
`LOCALE` (default en_US.UTF-8), `KEYMAP`, `KEYVARIANT`, `AUTOLOGIN`,
`SWAPFILE` yes|no, `CONSOLE` screen|serial (serial adds `console=ttyS0` for
machines without a screen). Progress lines start with `P <percent>`, a
failure with `E`.

## 5. Tests

| Test | What it checks |
|---|---|
| `tests/qemu/install-test.py ISO [--firmware uefi] [--encrypt] [--mode free] [--agent]` | boots the ISO with an empty 16 GB SATA disk, installs over the serial console, powers off, boots the disk alone (typing the disk passphrase when encrypted), logs in as the new user and checks hostname, administrator group, keyboard, removed live parts, GRUB package, ESP, encrypted root, greetd enabled and without autologin, root locked, `noatime`, no failed units; takes a screenshot of the login screen. `--agent` first tests the polkit agent in the live session |
| `tests/settings/headless-test.sh` | the installer window against a stand-in backend (screenshots), plus Settings and strata-admin ([SETTINGS.md](SETTINGS.md)) |

## 6. Results (2026-12-09)

QEMU without KVM (TCG software emulation, Core 2 Duo model, 1 GB, 2 CPUs,
SATA disk); two or three guests ran at once on a 4-core host, so the times
are far slower than real 2008 hardware with a hard disk would be.

| Run | Result | Install time | Installed system: login prompt after power-on | Memory in use at the login screen |
|---|---|---|---|---|
| BIOS, erase 16 GB disk, plus the polkit agent test | 11/11 checks | 550 s | 52 s | 122.6 MiB |
| UEFI 64-bit, erase, encrypted (LUKS2) | 12/12 checks | 589 s | 68 s (passphrase typed at 14 s) | 118.4 MiB |
| BIOS, free space next to an existing 6 GiB partition on a 24 GB disk | 11/11 checks | 553 s | 56 s | 117.7 MiB |

| Detail | Value |
|---|---|
| Partition layouts produced | BIOS: MBR, one bootable ext4 partition. UEFI + encryption: GPT, 512 MiB ESP, 1 GiB `/boot`, LUKS2 root. Free space: the old partition untouched, STRATA as partition 2 |
| Boot loader | `grub-pc` / `grub-efi-amd64` package installed; UEFI: NVRAM entry "STRATA" (booted through it) and `EFI/BOOT/BOOTX64.EFI` |
| Initramfs on the installed system | 15.6 MB, 21–22 kernel modules (`MODULES=dep`); the live one is 56 MB |
| Failed systemd units on the installed system | none |
| polkit agent memory (live session) | 10.0 MiB RSS, 1.7 MiB private (Pss_Anon) |

The UEFI and free-space runs used the build just before the final one; the
final build differs in the compositor's keyboard-focus fix and in dropping a
redundant live polkit rule, neither of which the installer uses.

Problems the install tests found and that are fixed:

| Found | Fix |
|---|---|
| The GRUB package was not installed: its dependency `ucf` was missing from the image, and the failure was hidden | `ucf` in the image; the backend now stops with an error if the package is not installed (a silent failure would break the first kernel update) |
| `swapoff -a` also turned off the live system's zram during the copy | only swap on the target disk is released |
| A pkexec request was granted without asking anyone on the live system | live-config adds its own password-less polkit rule at boot (expected on a live system); the test removes it, and the agent now logs each request so the test can tell |
| The password went to the first-run card under the password card | strata-wm: the newest keyboard-exclusive layer surface now gets the keys (it was the oldest) |
| polkitd forgets agents when it restarts | the agent registers again whenever polkitd reappears |

One kernel warning in a live-system log (an atomic memory allocation that
failed once during the copy on 1 GB) shows memory pressure during the
install; the install continued and finished normally.

## 7. Known gaps and Phase 5 TODO list

| Item | Planned |
|---|---|
| Secure Boot: the installed system boots unsigned GRUB, so Secure Boot must be off (2008-era machines have none; newer ones do) | known limitation ([TESTING.md](TESTING.md) §5.2) |
| Resizing existing partitions | not planned (T10); the window points to Windows Disk Management and GParted |
| The installer and Settings speak English only | known limitation |
| The live session offers the installer in the lens, but no "Install" item on the first-run card | **done in Phase 6** |
| i686 installer path (32-bit PAE kernel) is written but not tested | known limitation |
| Settings: VPN, night light, sticky/slow keys, magnifier are not there yet | night light, sticky and slow keys **done in Phase 6**; VPN and magnifier: known limitations |
| Printers that need a non-free driver from the manufacturer | not planned (driverless and Gutenprint/HPLIP cover most) |
