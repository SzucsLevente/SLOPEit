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

Since Phase 3, all compiled STRATA code is built inside a Debian 13 chroot
(`build/builder/builder.sh`, created automatically on the first build, about
350 MB under `build/cache/`), so it links against exactly the libraries the
image ships, whatever the build host is.

Result in `build/out/`:

| File | Contents |
|---|---|
| `strata-0.6-amd64-standard.iso` | hybrid ISO: DVD and USB stick, BIOS and UEFI (64- and 32-bit UEFI) |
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
| `--extra-packages a,b` | install more Debian packages, e.g. candidate programs to measure |
| `--suffix NAME` | name the image `strata-VERSION-ARCH-VARIANT-NAME.iso` so it does not replace the release image |

How the build works:

1. `packaging/build-debs.sh` compiles STRATA in the Debian 13 builder and
   packages `strata-base` (system tuning), `strata-prefetch`, `strata-wm`,
   `strata-theme` and `strata-fonts` into a local apt repository
   (library dependencies from `dpkg-shlibdeps`).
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
tests/qemu/boot-test.py build/out/strata-0.6-amd64-standard.iso --mem 1024
```

```bash
tests/qemu/boot-test.py build/out/strata-0.6-amd64-standard.iso --mem 2048 --firmware uefi
```

Programs (memory, start-up, idle CPU, a screenshot each; [APPS.md](APPS.md) §2):

```bash
build/build-iso.sh --extra-packages falkon,firefox-esr,evince,qpdfview,qt6ct --suffix measure
```

```bash
tests/qemu/apps-test.py build/out/strata-0.6-amd64-standard-measure.iso --mem 1024
```

Interactive (opens a window; `--vnc` for headless hosts):

```bash
tests/qemu/run.sh build/out/strata-0.6-amd64-standard.iso --mem 1024
```

Root filesystem integrity (after a `--keep-work` build):

```bash
sudo tests/check-rootfs.sh build/work/rootfs-amd64-standard
```

Both scripts emulate a Core 2 Duo on an i440FX chipset with an e1000 NIC by
default. Without KVM, QEMU emulates every instruction (TCG), which makes
wall-clock times 5–20× slower than real hardware. Boot *budgets* are checked on
real hardware or with KVM in Phase 7.

### 4.1 Results (Phase 2, 2026-12-08)

ISO `strata-0.2-amd64-standard.iso`, snapshot 20261201T000000Z, kernel
6.12.118+deb13-amd64. QEMU 8.2 without KVM (TCG), `-cpu core2duo -smp 2`,
i440FX, `-vga std`, e1000. Boot path: firmware → ISO GRUB → serial-console
menu entry → live-boot → systemd → getty.

| Test | Result |
|---|---|
| BIOS (SeaBIOS), 1024 MiB | GRUB menu 0.5 s · login prompt reached · **0 failed units** |
| UEFI (OVMF), 2048 MiB | GRUB menu 3.3 s · login prompt reached · **0 failed units** |
| Memory in use at the login, 1 GB (`MemTotal − MemAvailable`) | **102.8 MiB** (processes 19 MB, kernel slab 31 MB; 178 MB page cache is reclaimable) |
| Memory in use at the login, 2 GB | **124.2 MiB** |
| zram | active: 0.97 GiB (1 GB RAM) / 1.92 GiB (2 GB RAM), zstd, priority 100 |
| Running services | connman, wpa_supplicant, dbus-broker, earlyoom, journald, logind, udevd, getty |
| System bus | dbus-broker |
| Journal | volatile, 8 MB cap |
| I/O scheduler on the optical drive (rotational) | bfq |
| Network | wired DHCP via ConnMan on e1000 |
| `ldconfig` / hwdb / catalog updates at boot | skipped (image marked up to date) |
| `tests/check-rootfs.sh` | 0 converted symlinks · `dpkg --verify` clean · no build leftovers |
| ISO size | 540.5 MiB standard · 292.1 MiB free variant · build time 2 min 47 s |

Timing under TCG (kernel ≈ 30–36 s, userspace ≈ 78–86 s) says nothing about
real hardware: QEMU emulates every instruction. Half of the userspace time is
`live-config` (creates the live user on every live boot; absent on installed
systems). Real-hardware boot time is measured in Phase 7.

Findings that changed the system during testing:

| Finding | Change |
|---|---|
| The initramfs was 113 MB: GPU and network drivers plus 81 MB of firmware (64 MB for modern NVIDIA GPUs) | `zz-strata-slim` initramfs hook drops driver classes not needed to mount root → **56 MB** |
| 236 MiB "in use" at a text login on 1 GB: Transparent Huge Pages made the kernel raise its minimum free reserve to 44 MB (watermarks min/low/high 44/57/69 MB) | `transparent_hugepage=never` on the kernel command line → reserve 3.8 MB, **143 MiB** |
| `vm.watermark_scale_factor=125` (a common zram recommendation) cost another 34 MB of available memory on 1 GB | back to the kernel default → **103 MiB** |
| systemd re-ran ldconfig/hwdb/catalog updates on every live boot | `/etc/.updated` and `/var/.updated` stamps written at build time |
| `/var/lib/apt/lists/partial` was deleted by the clean-up | clean-up keeps it |
| `ps`, `free`, `sysctl` missing in the minimal base | `procps` added |

Non-free firmware is about half of the standard ISO (iwlwifi 111 MB, atheros
94 MB, amd-graphics 89 MB, nvidia-graphics 63 MB installed). Most of it is for
hardware newer than STRATA's targets, but it is kept: it costs only disk space,
never RAM or boot time (firmware is loaded only for present devices), and it
makes STRATA work on newer machines too. The ISO stays far below the 1.3 GB budget.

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
| i686 kernel and ISO: scripts written, not yet built or boot-tested (a kernel build takes 1–3 h) | not done: known limitation ([TESTING.md](TESTING.md) §5.2) |
| Reproducibility check (build twice, compare checksums, diffoscope) | **done in Phase 7**: `tests/reproducible.sh` ([TESTING.md](TESTING.md) §2) |
| Boot-time budget on real hardware / KVM; `strata-prefetch` gain measured on an HDD (in the live session it correctly does nothing) | `strata-bench` measures it on any machine; the test host has no KVM ([TESTING.md](TESTING.md) §4, §5.1) |
| `vm.watermark_scale_factor`: measure reclaim latency under memory pressure before deciding whether a higher value is worth its memory | kept at the kernel default: the 1 GB program runs (APPS.md §2) filled memory with zram behind it and killed nothing |
| `dpkg-db-backup.timer` (daily, small write to /var/backups) kept for recovery; revisit with the disk-write benchmark | kept: `strata-bench` measured 0 kB written in 60 s idle; the timer writes once a day |
| `/run/strata/boot-complete` is written at the text login; Phase 4 moves it to the shell's first frame | 4 |
| Installer: removes live packages, sets `MODULES=dep`, writes `/etc/machine-id`, installs `grub-pc` or `grub-efi-amd64` | 5 |
| Secure Boot: the ISO's GRUB is unsigned; machines with Secure Boot on must turn it off (target hardware predates it) | 7 (limitations) |
| ConnMan online check is off until the shell offers it as a setting | 4 |
| STRATA apt repository (signed, public) for updates of STRATA packages | 5 |
