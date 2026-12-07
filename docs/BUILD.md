# Building and testing the STRATA base system (Phase 2)

Phase 2 produces a bootable live ISO of the STRATA base system. It boots to a
text login (`strata` / `live`) with all of the system tuning from
[ARCHITECTURE.md](ARCHITECTURE.md) §2–§5 in place. The desktop arrives in Phases 3–4.

## 1. Build host

Recommended: **Debian 13** (x86_64), as root, ≥ 6 GB free disk, network access to
`deb.debian.org`, `security.debian.org` and `snapshot.debian.org`.

```bash
apt-get install mmdebstrap debian-archive-keyring squashfs-tools xorriso grub-pc-bin grub-efi-amd64-bin grub-efi-ia32-bin mtools dosfstools meson ninja-build pkg-config apt-utils gpgv qemu-system-x86 ovmf python3
```

Other hosts work too (it was developed on Ubuntu 24.04). If the host's
`debian-archive-keyring` predates Debian 13, pass a current keyring with
`--keyring` (from the `debian-archive-keyring` package of trixie). Only a
Debian 13 host gives bit-for-bit reproducible output, because the squashfs and
ISO tools' versions are part of the result.

## 2. Build

```bash
sudo build/build-iso.sh
```

Result in `build/out/`:

| File | Contents |
|---|---|
| `strata-0.2-amd64-standard.iso` | hybrid ISO: DVD and USB stick, BIOS and UEFI (64- and 32-bit UEFI) |
| `….iso.sha256` | checksum |
| `….packages` | every installed package and version |
| `….buildinfo` | snapshot, `SOURCE_DATE_EPOCH`, kernel, tool versions, sizes |
| `repo-amd64/` | STRATA's own packages as a local apt repository |

Options (`build/build-iso.sh --help`):

| Option | Effect |
|---|---|
| `--variant free` | no non-free firmware or microcode (ARCHITECTURE trade-off T1) |
| `--snapshot 20261201T000000Z` / `--no-snapshot` | pin package versions to a snapshot.debian.org timestamp (default from `build/config/build.conf`) or use the live mirror |
| `--keyring FILE` | archive keyring to verify Debian with |
| `--arch i386 --kernel-dir DIR` | experimental 32-bit build, see §5 |
| `--keep-work` | keep the root filesystem in `build/work/` (needed by `tests/check-rootfs.sh`) |

How the build works:

1. `packaging/build-debs.sh` builds `strata-base` (all system tuning) and
   `strata-prefetch` into a local apt repository.
2. `mmdebstrap` creates a minimal Debian 13 root filesystem from the package
   lists in `build/packages/`, with recommends off and documentation excluded
   (copyright files kept). Debian is verified against the archive keyring.
3. `build/hooks/customize.sh` sets locale, hostname and apt sources for the
   installed system, enables/disables services, rebuilds the initramfs (lz4)
   and removes everything that would make the image non-reproducible or carry
   build-host data (logs, machine-id, caches).
4. The root filesystem becomes `live/filesystem.squashfs` (zstd level 19).
5. GRUB core images are built **from the target's own GRUB** (not the host's):
   BIOS El Torito, x86_64 UEFI and i386 UEFI, plus a FAT ESP image with a fixed
   volume id. An embedded config finds the medium by a per-build marker file.
6. `xorriso` assembles a hybrid ISO; all timestamps are `SOURCE_DATE_EPOCH`
   (the last git commit's time).

## 3. Where each setting lives

All tuning is shipped in the `strata-base` package (`packaging/strata-base/root/`), so
installed systems get fixes through apt. Debian packages' own files are never edited:
STRATA uses drop-in directories, a dpkg diversion (os-release only), or a
`--config` option (ConnMan).

| Setting | File |
|---|---|
| zram size/algorithm | `/usr/lib/systemd/zram-generator.conf.d/90-strata.conf` |
| sysctl (swappiness, writeback, …) | `/usr/lib/sysctl.d/90-strata.conf` |
| I/O schedulers, HDD read-ahead | `/usr/lib/udev/rules.d/60-strata-iosched.rules` |
| journal in RAM | `/usr/lib/systemd/journald.conf.d/90-strata.conf` |
| stop/device timeouts | `/usr/lib/systemd/system.conf.d/90-strata.conf` |
| ConnMan (network + NTP) | `/usr/share/strata/connman/main.conf` via `connman.service.d/90-strata.conf` |
| earlyoom thresholds | `/usr/share/strata/earlyoom.env` via `earlyoom.service.d/90-strata.conf` |
| TLP | `/etc/tlp.d/90-strata.conf` |
| plocate weekly, AC only | `plocate-updatedb.{timer,service}.d/90-strata.conf` |
| initramfs lz4 | `/etc/initramfs-tools/conf.d/90-strata` |
| GRUB defaults (installed system) | `/etc/default/grub.d/90-strata.cfg` |
| no docs on disk | `/etc/dpkg/dpkg.cfg.d/90-strata-nodoc` |
| hardware adaptation | `strata-hwtune.service` → `/usr/lib/strata/strata-hwtune` |
| boot read-ahead | `strata-prefetch.service` (package `strata-prefetch`) |

## 4. Testing in QEMU (no GPU acceleration)

Automated boot test: real firmware → GRUB → kernel → login, driven over the
serial port, with a plain `-vga std` frame buffer. It logs in and records
`systemd-analyze`, memory use, running services, failed units and the tuning
state into `tests/out/*.json`:

```bash
tests/qemu/boot-test.py build/out/strata-0.2-amd64-standard.iso --mem 1024
```

```bash
tests/qemu/boot-test.py build/out/strata-0.2-amd64-standard.iso --mem 2048 --firmware uefi
```

Interactive (opens a window; `--vnc` for headless hosts):

```bash
tests/qemu/run.sh build/out/strata-0.2-amd64-standard.iso --mem 1024
```

Root filesystem integrity (after a `--keep-work` build):

```bash
sudo tests/check-rootfs.sh build/work/rootfs-amd64-standard
```

Both scripts emulate a Core 2 Duo on an i440FX chipset with an e1000 NIC by
default. Without KVM, QEMU emulates every instruction (TCG), which makes
wall-clock times 5–20× slower than real hardware. Boot *budgets* are checked on
real hardware or with KVM in Phase 7.

@RESULTS@

## 5. i686 (experimental)

```bash
build/kernel-i686/build-kernel.sh
```

```bash
sudo build/build-iso.sh --arch i386 --kernel-dir build/out/kernel-i386
```

```bash
tests/qemu/boot-test.py build/out/strata-0.2-i386-standard.iso --arch i386 --cpu n270
```

`build-kernel.sh` downloads Debian 13's kernel source and Debian's amd64
configuration (all verified against the archive signature), converts the
configuration to 32-bit PAE (`build/kernel-i686/config-686-pae`) and builds
`.deb` packages plus the `linux-image-strata-686-pae` metapackage. The i386 ISO
is BIOS-only. On i386 the package build needs `gcc-multilib` on an amd64 host.

## 6. Phase 2 open items

These are known and deliberately left for later phases:

| Item | Phase |
|---|---|
| i686 kernel and ISO: scripts written, not yet built or boot-tested here (a kernel build takes 1–3 h) | 7 |
| Reproducibility check (build twice, compare checksums, diffoscope) | 7 |
| Boot-time budget on real hardware / KVM; `strata-prefetch` gain measured on an HDD | 7 |
| `/run/strata/boot-complete` is written at the text login; Phase 4 moves it to the shell's first frame | 4 |
| Installer: removes live packages, sets `MODULES=dep`, writes `/etc/machine-id`, installs `grub-pc` or `grub-efi-amd64` | 5 |
| Secure Boot: the ISO's GRUB is unsigned; machines with Secure Boot on must turn it off (target hardware predates it) | 7 (limitations) |
| ConnMan online check is off until the shell offers it as a setting | 4 |
| STRATA apt repository (signed, public) for updates of STRATA packages | 5 |
