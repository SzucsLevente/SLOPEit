# STRATA — Architecture (Phase 1)

STRATA is a Debian-based, Wayland-only desktop distribution for 2008-era PCs. This document
fixes the base system, the desktop stack, the resource budgets and the build strategy. The
interface concept, mockups and shortcuts are in [DESIGN.md](DESIGN.md).

Versions refer to Debian 13 "trixie" (current stable, released August 2025) unless stated
otherwise.

---

## 0. Decisions at a glance

| Area | Decision | One-line reason |
|---|---|---|
| Base | **Debian 13 "trixie" minimal** (x86_64); i686 build marked experimental | best hardware support and package count, 5-year security support |
| Init | **systemd**, trimmed to ~20 units | Debian's only first-class init; parallel start and socket activation are what make HDD boots fast |
| D-Bus | **dbus-broker** | fewer wakeups and less RAM than dbus-daemon |
| Kernel | Debian stock `linux-image-amd64` (6.12 LTS) | widest driver/firmware coverage; no custom-kernel maintenance on x86_64 |
| Display | **Wayland, own wlroots 0.18 compositor in C**, pixman renderer by default, GLES2 where proven safe | the layered UI needs a compositor anyway; wlroots + damage tracking costs less than Xorg + picom |
| Shell | **C11 + pixman + fcft** (font rendering) + GLib main loop, one process | no toolkit startup, ~14 MB, software rendering native |
| Build environment | **Debian 13 builder chroot** (`build/builder/`) for all compiled code | links against exactly the libraries the image ships, whatever the host |
| STRATA apps (settings, installer, software) | **C + GTK 3** | GTK 3 renders with cairo (CPU), is accessible, themable and already resident for third-party apps |
| Login | **greetd** + `strata-greet` | 1 MB daemon; the greeter reuses the compositor and lock-screen UI |
| Network | **ConnMan + wpa_supplicant** | ~9 MB vs ~20 MB for NetworkManager; wpa_supplicant has the widest old-driver compatibility |
| Audio | **PipeWire + WirePlumber + pipewire-pulse**, socket-activated | requirement; started only when the first client connects |
| Power | **TLP** (+ logind for lid/suspend) | no resident daemon; runs on boot and on power-source change |
| Memory | **zram** (zstd, lz4 on weak CPUs) + **earlyoom** | RAM compression instead of HDD swap; prevents thrash lock-ups on 1 GB |
| Disk | ext4 `noatime`, BFQ on HDD, volatile journal, `/tmp` on tmpfs, boot prefetcher | fewer seeks and writes on spinning disks |
| Build | **mmdebstrap + own ISO assembly** (squashfs zstd, xorriso, GRUB BIOS+UEFI), pinned to snapshot.debian.org | reproducible, small, fully scripted |
| Live | **live-boot** (+ optional `toram`) | well-tested Debian live stack |
| Installer | **own `strata-install`** (GTK 3 front end + POSIX sh backend) | small and on-brand; scope deliberately narrow (see T10) |
| Packaging of STRATA code | Debian packages in a signed STRATA apt repo | the installed system updates STRATA components with apt like everything else |

---

## 1. Base system choice

### 1.1 Comparison

| Criterion | Debian 13 minimal | Void Linux (glibc) | Alpine 3.2x |
|---|---|---|---|
| Release model | fixed stable, 3 y security + 2 y LTS (to ~2030) | rolling | fixed, 2 y per branch |
| Packages | ~69 000 binary packages | ~15 000 | ~25 000 (incl. community) |
| Old Wi-Fi firmware | `firmware-iwlwifi`, `-atheros`, `-realtek`, `-misc-nonfree`, `-brcm80211`, `b43-fwcutter` | `linux-firmware-network` (complete) | `linux-firmware-*` (complete) |
| libc | glibc (Firefox, Flatpak, proprietary apps just work) | glibc | musl (some apps, Flatpak runtimes and glibc binaries need workarounds) |
| Init / idle RAM | systemd: ~25 MB for PID 1 + journald + udevd + logind + bus | runit: ~8 MB | OpenRC: ~8 MB |
| i686 | userland still built; **no i386 kernel or installer in 13** | yes (i686 repo) | yes (x86) |
| wlroots 0.18, PipeWire 1.4, GTK 3.24, Firefox ESR | all in stable | all | all |
| Security tracking | Debian Security Team, DSA/DLA, reproducible-builds effort | best effort | good |

### 1.2 Decision: Debian 13 minimal

* **Stability is a stated requirement**, and only Debian offers a frozen, security-maintained
  base for five years. Void is rolling, so every update can change the ABI under our compositor.
* **Hardware coverage** is about the kernel and firmware, and Debian's generic kernel plus its
  firmware packages match Void and Alpine. Debian also maps hardware IDs to the firmware
  package they need, which our installer reuses.
* **Package count and glibc** matter for an everyday OS: Firefox ESR, LibreOffice, printer
  drivers and Flatpak work without musl workarounds.
* **The overhead gap is ~17 MB of RAM** (systemd vs runit). That fits the 250 MB budget (§9.1).
  Boot time does not get worse: systemd's parallel start-up and socket activation are an
  advantage on slow disks.

### 1.3 i686 (optional build): honest status

Debian 13 no longer ships an i386 kernel or installer and officially supports i386 only for
running 32-bit programs on 64-bit systems. The i386 *userland* is still built and gets security
updates in trixie.

STRATA's i686 build therefore uses:

* Debian 13 i386 userland (same package list, same wlroots/GTK versions as x86_64), and
* a **STRATA-built kernel** from the trixie `linux` source package with Debian's former
  `686-pae` configuration. CI rebuilds it whenever Debian publishes a kernel security update.

It is marked **experimental**. Who needs it: CPUs without 64-bit support, mainly the netbook
Atom N270/N280 and Z5xx (2008–2010), and Core Duo / Pentium M laptops. Every Core 2, Athlon 64
and Atom N4xx/D4xx+ runs the x86_64 build.

Known gaps of the i686 build (detailed in Phase 7):
* Mozilla ended 32-bit Linux Firefox support with ESR 140 (end of life 2026-09), so **i686 has no
  Firefox ESR**. It uses the WebKitGTK-based browser option (§7).
* Pentium M "Banias" CPUs do not advertise PAE, so the kernel needs `forcepae`; this is added
  automatically by the boot menu entry "Legacy CPU".
* BIOS boot only (32-bit UEFI tablets are out of scope).

If you prefer, the alternative is to drop i686 entirely, or to base *only* the i686 build on
Void. I recommend neither: the first loses the netbooks, and the second doubles the
packaging work.

---

## 2. Init, services and boot path

### 2.1 Enabled at boot (system)

| Unit | Why |
|---|---|
| systemd-journald (volatile, `RuntimeMaxUse=8M`) | logs in RAM, no HDD writes (see T7) |
| systemd-udevd, systemd-logind, dbus-broker | device events, seats/sessions, IPC |
| connman, wpa_supplicant (D-Bus activated by ConnMan) | network, and NTP time sync (ConnMan's built-in client; no separate time daemon) |
| earlyoom | OOM protection on 1 GB machines |
| greetd | login |
| strata-prefetch (oneshot, before `sysinit.target`) | HDD read-ahead of the boot file set (§3.4) |
| tlp (oneshot) | applies power settings, then exits |
| systemd-zram-setup@zram0 (via `systemd-zram-generator`) | compressed swap |

### 2.2 Started only on demand (socket, D-Bus or udev activation)

`udisks2` (first mount), `cups` (socket), `avahi-daemon` (by cups), `ipp-usb` (USB printer
plugged in), `bluetooth` (adapter present), `polkitd` (first agent or authorization request),
`packagekitd` (software centre, exits after 5 min idle), `xdg-desktop-portal*` (first portal
call), `gvfsd*` (file manager), `pipewire`/`wireplumber`/`pipewire-pulse` (user sockets),
`Xwayland` (first X11 client, via wlroots lazy mode), `at-spi-bus` (screen reader enabled).

### 2.3 Masked / removed

`apt-daily*.timer` (replaced by `strata-update.timer`: weekly refresh, on AC, lowest priority; switched back on by Settings' automatic security updates), `man-db.timer`,
`e2scrub_all.timer`, `fstrim.timer` (re-enabled only on non-rotational disks), `cron`,
`rsyslog`, `plymouth`, `ModemManager` (installable), `cups-browsed` (CUPS 2.4 discovers
driverless printers itself), `unattended-upgrades` (Python, wakes daily).

### 2.4 Boot chain

```
BIOS/UEFI → GRUB (menu hidden, 1 s; Esc shows it)
         → linux 6.12 + initramfs (initramfs-tools, MODULES=dep, COMPRESS=lz4)
         → systemd → strata-prefetch → local-fs → basic → greetd
         → strata-wm --greeter + strata-greet       (login screen)
         → [user logs in]
         → strata-session → strata-wm → strata-shell (first frame)
```

LZ4 initramfs: it is ~25 % larger than zstd but decompresses 3–4× faster, which is the better
trade on a 2 GHz Core 2 reading at 60–80 MB/s. A STRATA initramfs hook drops GPU,
network and media drivers and their firmware, which are not needed to mount root
(live image: 113 MB → 56 MB; installed systems use `MODULES=dep`). No Plymouth: it costs ~1 s and ~10 MB, and
the greeter appears soon enough that a splash adds nothing.

---

## 3. Memory, storage and I/O tuning

### 3.1 zram

* `systemd-zram-generator`: `zram-size = min(ram, 4096)` for RAM ≤ 2 GiB, `ram / 2` above;
  `compression-algorithm = zstd`, switched to `lz4` by `strata-probe` on single-core or Atom
  CPUs, where zstd's compression cost shows up as UI stalls.
* Sysctl: `vm.swappiness=150` (zram is far cheaper than dropping page cache on an HDD),
  `vm.watermark_boost_factor=0`; `vm.watermark_scale_factor` stays at the default
  (the often recommended 125 cost 34 MB of available memory on 1 GB, measured),
  `vm.page-cluster=0` (no swap read-ahead on zram), `vm.vfs_cache_pressure=50` (keep
  dentries/inodes, because a re-read means a seek), `vm.dirty_writeback_centisecs=1500`,
  `vm.dirty_expire_centisecs=3000` (batch writes; TLP lengthens these on battery).
* zswap is disabled on the kernel command line (`zswap.enabled=0`); it would duplicate zram.
* **No disk swap by default.** The installer offers a swap file only for hibernation (see T11).

### 3.2 earlyoom

`earlyoom -m 4 -s 10 --prefer '(Web Content|firefox|falkon|QtWebEngine)' --avoid
'(strata-wm|strata-shell|strata-lock|Xwayland|greetd)'`. The kernel OOM killer only acts after
minutes of zram/HDD thrashing; earlyoom acts at 4 % free RAM and kills a browser tab before the
desktop freezes.

### 3.3 Disks and filesystems

* **ext4**, mounted `noatime,commit=30`. Btrfs is rejected: copy-on-write fragments files on an
  HDD and costs CPU for checksums and compression.
* **I/O scheduler** (udev rule): `bfq` for rotational disks (keeps the UI responsive while
  something copies), `mq-deadline` for SATA SSDs, `none` for NVMe.
* `/tmp` on tmpfs (size 25 %); `journald` volatile; browser disk cache capped at 128 MB (Firefox policies, QtWebEngine flags).
* `plocate` database updates weekly with `ionice -c3`, only on AC power.

### 3.4 `strata-prefetch` (HDD boot accelerator, C, ~400 lines, Phase 2)

* **Learn mode** (first boot after install or update): a fanotify `FAN_OPEN` listener records
  every file opened until `strata-shell` reports its first frame.
* **Replay mode** (later boots): first unit to run; it reads the list, sorts files by their
  physical block (`FIEMAP`) and issues `readahead(2)` in disk order. Random seeks become one
  sequential sweep.
* The list is rebuilt after package upgrades (an apt hook drops a stamp file).
* Same idea as Ubuntu's former `ureadahead`. Expected gain is 30–40 % of userspace boot time on
  a 5400 rpm disk. On SSDs it detects `rotational=0` and exits.

---

## 4. Hardware support

### 4.1 Kernel parameters (default)

`quiet loglevel=3 zswap.enabled=0 transparent_hugepage=never`.

`transparent_hugepage=never` was added after measuring (Phase 2): with THP on, the
kernel keeps a 44 MB minimum free reserve on a 1 GB machine to assemble 2 MB pages,
and compacts memory in the background. Turning it off cut memory in use at a text
login from 236 MiB to 143 MiB. `vt.global_cursor_default=0` follows in Phase 4,
when the text console is no longer the user interface.

CPU vulnerability mitigations stay **on** (see T5); Settings › Performance can turn them off
with a warning.

### 4.2 Firmware shipped on the ISO

| Package | Covers (old hardware examples) |
|---|---|
| `firmware-iwlwifi` | Intel 3945ABG, 4965AGN, 5100/5300, 6200, 1000-series |
| `firmware-atheros` | AR9271/AR7010 USB (ath9k_htc), ath10k; ath5k/ath9k PCI need none |
| `firmware-realtek` | RTL8187SE, RTL8188/8192CE/CU, RTL8723, r8169 NIC firmware |
| `firmware-misc-nonfree`, `firmware-mediatek` | Ralink rt2x00/rt2800 USB/PCI, MediaTek MT7601U/MT76 |
| `firmware-amd-graphics` | Radeon HD 2000–6000 (`radeon/*`: needed for KMS and UVD video decode) |
| `firmware-nvidia-graphics` | nouveau firmware for GeForce 8/9/200/300 |
| `firmware-brcm80211` | Broadcom brcmsmac (BCM4313, BCM43224/5) |
| `firmware-libertas`, `firmware-zd1211` | Marvell, ZyDAS USB sticks |
| `b43-fwcutter` | Broadcom BCM43xx b43 driver: the firmware is **not redistributable**; the installer offers to download and extract it if such a card is detected and a network is available |
| `intel-microcode`, `amd64-microcode` | CPU errata fixes |

All of these except `b43-fwcutter` are binary blobs from Debian's `non-free-firmware`
component: redistributable, but not open source (see T1).

### 4.3 GPU support and renderer selection

`strata-wm` chooses its renderer at start-up from this table and falls back to pixman if the
GLES2 renderer fails to initialise **or** its measured frame time is worse than pixman's.

| GPU family (examples) | Kernel driver | Mesa (trixie) | STRATA renderer |
|---|---|---|---|
| Intel GMA 950/3100 (gen3, 945/G33) | i915 | i915 (Gallium, GLES2 partial) | **pixman** (driver too buggy to trust) |
| Intel GMA X3100/X4500, HD (gen4–gen7.5) | i915 | crocus | GLES2 |
| Intel GMA 500/600 (PowerVR, Atom Z5xx) | gma500_gfx (KMS only) | none | **pixman** |
| ATI Radeon HD 2000–6000 (incl. HD 4000) | radeon | r600 | GLES2 |
| ATI Radeon X1000 and older | radeon | r300 (GLES2 limited) | pixman |
| Nvidia GeForce 8/9/200/300 | nouveau | nv50 | GLES2 (pixman if reclocking hangs) |
| VIA, SiS, any GPU without KMS | simpledrm (VESA/EFI framebuffer) | none | pixman |
| Any machine without working GL | — | — | **pixman, never llvmpipe** |

**pixman, never llvmpipe:** llvmpipe emulates a whole 3D pipeline on the CPU, while pixman does
2D compositing with SSE2 directly. For rectangles and copies, pixman is several times faster and
uses ~60 MB less RAM.

Without hardware GL, clients get: `GSK_RENDERER=cairo` (GTK 4), `QT_QUICK_BACKEND=software`,
Firefox software WebRender (default), mpv `--vo=gpu` with GL and `--vo=wlshm` without.
Video decode: VA-API via `i965-va-driver` (Intel gen4–gen9) and `mesa-va-drivers` (r600 UVD).

---

## 5. Networking, audio, power, printing, USB, Bluetooth

| Function | Component | Notes |
|---|---|---|
| Network | ConnMan 1.4x + wpa_supplicant | Wired DHCP, Wi-Fi (WPA/WPA2 personal and enterprise; WPA3 with the optional iwd backend), tethering, VPN plugins (OpenVPN, WireGuard). Shell and Settings use ConnMan's D-Bus API. iwd backend optional |
| DNS | ConnMan's internal proxy | no separate resolver daemon |
| Audio | PipeWire 1.4, WirePlumber 0.5, pipewire-pulse | socket-activated user units; shell connects 3 s after its first frame so audio start-up is outside the boot path; quantum 1024 on weak CPUs (Phase 6) |
| Bluetooth | BlueZ 5 | only when an adapter exists; audio via PipeWire |
| Power | TLP 1.8, logind | lid → suspend; battery read from sysfs by the shell (UPower is not installed: −6 MB) |
| Printing | CUPS 2.4 + cups-filters + ipp-usb + avahi | driverless (IPP Everywhere, AirPrint, IPP-over-USB) set up automatically by a udev/CUPS hook; Gutenprint, HPLIP-hpcups and SpliX installable for older USB printers (Phase 6) |
| USB storage | udev netlink in `strata-shell` + udisks2 on demand | toast "Open / Eject"; auto-mount on by default; `flush` mount option on FAT/exFAT to reduce data loss on removal |
| Time | ConnMan's built-in NTP client | systemd-timesyncd is not installed: one daemon fewer |

---

## 6. Desktop stack

### 6.1 Wayland vs X11

| Criterion | Wayland (own wlroots compositor) | X11 (Xorg + minimal WM) |
|---|---|---|
| Idle RAM | compositor + 2 output buffers ≈ 24 MB | Xorg 25–35 MB + WM 3–5 MB (+ picom 15 MB for any effect) |
| Software rendering | pixman + per-surface damage tracking; only changed pixels are composited | apps draw straight into the framebuffer, cheapest of all **as long as nothing is composited** |
| Our layered UI (sliding panels, dim, animations) | native in the compositor | needs a compositing manager, which costs as much as Wayland or more |
| Tearing | none (page flips) | tears unless TearFree/compositor |
| HiDPI, mixed DPI, 1024×600 | per-output integer + fractional scale | one global DPI |
| Lock screen / input security | ext-session-lock-v1: crash-safe; clients cannot read other clients' input | lockers can be bypassed by crashes; any client can log keys |
| Old drivers | needs KMS: present for i915, gma500, radeon, nouveau; simpledrm otherwise | VIA/SiS DDX drivers exist but are unmaintained |
| Legacy X11 apps | Xwayland, started lazily | native |

**Decision: Wayland.** X11's one real advantage, zero compositing cost, disappears as soon as
the UI has layers and motion, which this project requires. With wlroots' scene graph, a static
desktop costs nothing per frame, and an animation only re-composites the damaged rectangles.
Wayland also gives per-output scaling, tear-free output and a secure lock screen without extra
daemons.

### 6.2 Components and process model

```
greetd (root)
└── strata-session (sh: environment, low-end probe, starts compositor)
    └── strata-wm                      C, wlroots 0.18 scene graph, pixman | gles2
        ├── strata-shell               C: Spine, Context/System strata, lens, toasts, OSD,
        │                              notification daemon, polkit agent, USB watcher,
        │                              screenshot UI, a11y (ATK/AT-SPI)
        ├── strata-lock                C, ext-session-lock-v1 + PAM (spawned on lock)
        ├── Xwayland                   lazy: first X11 client only
        └── applications               one transient systemd --user scope each (accounting, earlyoom targets)

systemd --user: pipewire*, wireplumber (socket), xdg-desktop-portal(-wlr,-gtk) (D-Bus), gvfs (D-Bus)
```

* **Why the shell is a separate process:** if the shell crashes, apps keep running and the
  compositor restarts the shell within 300 ms (at most 5 times a minute, then a TTY message).
  One shell process instead of one per panel saves ~10 MB per avoided process.
* **Why not GTK for the shell:** GTK 3 layer-shell panels cost ~25 MB and 300–500 ms to start.
  The shell draws a few rectangles, lines and text runs, which pixman + fcft (the stack used by
  the `foot` terminal) do in ~14 MB with ~60 ms start-up.
* **Why C (not Rust/Zig):** wlroots is a C API that changes between releases. Writing against it
  directly avoids binding maintenance, and Debian packaging of C/meson projects is the simplest.
  Code is built with `-D_FORTIFY_SOURCE=3 -fstack-protector-strong`, run under ASan/UBSan in CI,
  and the lens parsers (math, prefixes) are fuzzed with libFuzzer.
* **GLib main loop in the shell** (not in the compositor): the polkit agent library and ATK
  are GObject-based, so the shell uses GLib's loop with the Wayland fd as a GSource. The
  compositor keeps `wl_event_loop` and links no GLib.

### 6.3 Wayland protocols

Standard: xdg-shell, xdg-decoration, wlr-layer-shell, ext-session-lock-v1,
wlr-foreign-toplevel-management, wlr-screencopy (screenshots, screen-cast portal), wp-fractional-scale, wp-viewporter, wp-presentation-time, wlr-output-management,
wlr-gamma-control (night light), ext-idle-notify, idle-inhibit, primary-selection,
wlr-data-control (clipboard history), linux-dmabuf, text-input-v3 / input-method-v2,
virtual-keyboard, pointer-constraints, relative-pointer, xdg-activation, single-pixel-buffer,
cursor-shape, content-type, tearing-control.

Private: **`strata-shell-v1`** (XML in `src/protocols/`): levels (list, create, rename, go),
window → level/position tags, layout commands (FILL/PAIR/float), stratum toggles from
compositor keybindings, visual-tier broadcast, frame-miss reports for the runtime guard. Only
`strata-shell` and `strata-lock` may bind it; the compositor checks the client's executable via
`SO_PEERCRED` and `/proc/<pid>/exe`.

### 6.4 Configuration files

| File | Format | Owner |
|---|---|---|
| `/usr/share/strata/defaults/strata.conf` | INI | distribution defaults |
| `~/.config/strata/strata.conf` | INI (only changed keys) | Settings app |
| `~/.config/strata/keys.conf` | INI `combo = action` | Settings › Keyboard |
| `/usr/share/strata/themes/*.theme` | INI token file | theme engine (§8) |
| `~/.local/state/strata/` | lens frecency, last level layout | shell, batched writes |

The compositor and shell reload on `SIGHUP` or an IPC message from Settings; no polling, no
inotify on hot paths.

---

## 7. Application selection (final; measured in Phase 6)

Chosen by measurement on 1 GB and 2 GB machines in QEMU (method, figures and
screenshots: [APPS.md](APPS.md) §1–2). The cost is the drop in MemAvailable on
a 1 GB machine.

| Role | Pick | Toolkit | Cost (1 GB) | Alternative / note |
|---|---|---|---|---|
| File manager | PCManFM | GTK 3 | 14 MiB | drives come from the shell (udisks2 on demand), no gvfs |
| Terminal | foot | none (pixman) | 9 MiB | |
| Text editor | Mousepad | GTK 3 | 19 MiB | |
| Web | **Falkon** (QtWebEngine) | Qt 6 | 190 MiB, 3 tabs | Firefox ESR 140: 301 MiB, 13 processes, optional in Settings › Software (T24). i686: WebKitGTK-based browser (T8) |
| Images | Ristretto | GTK 3 | 26 MiB | |
| Media | mpv | own OSC | 43 MiB without a GPU (`vo=wlshm`, T25) | VA-API where supported |
| PDF | **qpdfview** | Qt 6 | 37 MiB | Evince: same memory, 117 MB more disk; Atril rejected (pulls WebKitGTK, 445 MB) (T23) |
| Archives | Xarchiver + 7-Zip | GTK 3 | 11 MiB | `unar` dropped (GNUstep runtime) |
| Screenshots | grim + slurp backends, UI in `strata-shell` | — | 0 MB resident | |
| Settings | **strata-settings** | GTK 3 | 16 MiB | Phase 5 |
| Software | **Settings › Software**: AppStream search + curated list | GTK 3 | one `appstreamcli` process per search | replaces the planned `strata-software` + PackageKit: no resident daemon (APPS.md §7) |
| Installer | **strata-install** | GTK 3 + sh | live session only | Phase 5 |
| Screen reader | Orca | GTK 3 / Python | 70–90 MB when enabled | optional install (T3) |
| Flatpak | `flatpak` + Flathub, **off by default** | — | 0 until enabled | Settings › Software |

Rule for third-party apps: **no libadwaita apps in the default set**, because libadwaita ignores
GTK themes, which would break the unified look (T4).

---

## 8. Theme engine (single source of truth)

```
/usr/share/strata/themes/basalt.theme   (tokens: colours, accent, fonts, sizes, line, chamfer)
                │
        strata-themegen  (C, runs in < 100 ms on accent/theme change)
                │
   ┌────────────┼──────────────┬───────────────┬──────────────┬─────────────┐
   ▼            ▼              ▼               ▼              ▼             ▼
GTK 3 theme   GTK 4 css      Qt 5/6         foot.ini        mpv OSC      compositor/shell
"Strata"      (libadwaita    qt5ct/qt6ct    colours         colours      (read tokens
(full CSS)    named colours  palette +                                   directly)
              + widget css)  Fusion style
```

Output goes to `~/.local/share/themes/Strata/` and `~/.config/{gtk-4.0,qt5ct,qt6ct,foot,mpv}`.
Running GTK 3 apps reload when the `gtk-theme` GSetting toggles. Qt apps pick up the change on
their next start (a known limitation). The cursor theme and icon theme follow the
token file too.

---

## 9. Budgets

### 9.1 RAM at idle on the desktop (x86_64, 2 GB machine, no apps open)

Measured as `MemTotal − MemAvailable` 60 s after the shell's first frame (includes the kernel).

| Component | Budget (MB) |
|---|---|
| Kernel: code, slab, page tables, kernel stacks, modules | 45 |
| systemd PID 1 | 7 |
| systemd-journald (volatile) + its /run storage | 8 |
| systemd-udevd | 4 |
| systemd-logind | 3 |
| dbus-broker (system + session) | 4 |
| connmand + wpa_supplicant | 9 |
| earlyoom, greetd | 2 |
| systemd --user | 5 |
| PipeWire + WirePlumber + pipewire-pulse | 22 |
| polkitd | 7 |
| strata-wm incl. 2 × 1366×768 scan-out buffers (8 MB) | 24 |
| strata-shell (fonts, glyph cache, surfaces) | 14 |
| tmpfs (/run, /tmp, /dev/shm) contents | 4 |
| **Design total** | **158** |
| Headroom to the 250 MB budget | 92 |

**Measured (Phase 2, text login of the live system, QEMU):** 102.8 MiB on 1 GB and
124.2 MiB on 2 GB, for everything in the table except PipeWire, polkitd and the two
STRATA desktop processes (together 67 MB in the design). See [BUILD.md](BUILD.md) §4.1.

**Measured (Phase 3, compositor + one terminal, QEMU, software rendering):** 121.9 MiB on
1 GB and 145.4 MiB on 2 GB; `strata-wm`'s own memory is 2.8 MiB (budget 24 MB, which also
covers scan-out buffers). The same test confirmed the cost of the often recommended
`vm.watermark_scale_factor=125`: 35 MB of available memory on 1 GB and 70 MB on 2 GB.

**On 1 GB:** same 160 MB, leaving ~800 MB plus zram (~1 GB virtual at ~2.5–3× compression).
Realistic use: the desktop plus a light browser with 3–5 tabs, or office plus file manager.

### 9.2 Boot to desktop (Core 2 Duo, 5400 rpm HDD, 2 GB; measured from GRUB hand-off)

| Stage | Budget |
|---|---|
| GRUB: 1 s hidden menu + load kernel and lz4 initramfs | 2.5 s |
| Kernel init, device probe | 2.0 s |
| initramfs: find root, mount (no fsck when clean) | 0.8 s |
| systemd: prefetch replay + `local-fs.target` | 2.5 s |
| systemd: `basic.target` → greetd | 2.0 s |
| Greeter first frame | 1.0 s |
| *(user types password — excluded)* | — |
| Session: compositor + shell first frame | 1.5 s |
| **Total** | **12.3 s** (budget 20 s, 7.7 s headroom) |

Notes: BIOS POST time (2–10 s on old machines) is outside our control and excluded;
`systemd-analyze` reports it on UEFI machines for reference. The first boot after
install has no prefetch list and is allowed 25 s. With autologin (optional in installer), the
"desktop" timestamp is directly comparable.

### 9.3 Idle CPU

Target: < 1 % average over 60 s, < 30 wakeups/s for STRATA processes (powertop).

Rules for every STRATA process:
* no polling timers; everything is event-driven (Wayland, D-Bus signals, udev netlink, timerfd);
* the clock uses one timerfd aligned to the next minute boundary (seconds are never shown);
* battery: udev `power_supply` change events + one 60 s timerfd while discharging only;
* no animation runs when nothing changes; frame callbacks are requested only while animating;
* blinking cursors in the lens stop blinking after 10 s, like GTK does.

### 9.4 Frame budget

| Tier | Target | What is allowed |
|---|---|---|
| FULL | 60 fps, p95 frame ≤ 18 ms during animations | full §6 motion set |
| LITE | ≥ 30 fps feel; animations ≤ 90 ms (≈ 5 frames) | shorter motion, no shelf/dim |
| STILL | instant | no animation |

### 9.5 Disk

| Item | Budget |
|---|---|
| ISO (x86_64) | ≤ 1.3 GB (Phase 2, base system: 540 MiB; firmware-free variant 292 MiB) |
| Installed system (without Firefox ESR / Flatpak) | ≤ 4.5 GB |
| Minimum disk for installation | 12 GB (recommended 20 GB+) |
| Writes at idle | ~0 (journal in RAM, `noatime`, frecency flushed ≤ 1/min, no timers that write) |

---

## 10. Build, release and update strategy

* **Builder:** `build/build-iso.sh` (Phase 2) runs on any Debian 13 host or container:
  1. `mmdebstrap --variant=minbase` with the package lists in `build/packages/*.list`, from
     `snapshot.debian.org` pinned to a timestamp (`build/snapshot.conf`);
  2. adds the local STRATA apt repo (our components, built from `src/` as `.deb`);
  3. applies `build/overlay/` (configs from §2–§5) and hook scripts;
  4. builds `filesystem.squashfs` (`mksquashfs -comp zstd -Xcompression-level 19 -reproducible`);
  5. assembles a hybrid ISO with GRUB for BIOS (i386-pc) and UEFI (x86_64-efi), via `xorriso`
     with fixed timestamps.
* **Reproducibility:** `SOURCE_DATE_EPOCH` from the git commit, snapshot pinning, sorted file
  lists, `--modification-date` for the ISO. Phase 7 includes a script that builds twice and
  compares checksums (diffoscope on mismatch).
* **zstd for squashfs** (not xz): on a 2008 CPU, decompression speed limits live boot more than
  the USB/DVD read speed. zstd-19 is within ~5 % of xz's size and decompresses 3–5× faster.
* **Live mode:** live-boot with menu entries *Live*, *Live (copy to RAM — needs 2 GB)*,
  *Live (safe graphics: pixman, no KMS modeset)*, *Install*, *Legacy CPU* (i686: `forcepae`).
* **Updates:** Debian security + updates, and the STRATA repo on GitHub Pages (signed with a
  project key shipped in `strata-archive-keyring`, which may provide only `strata-*`
  packages). `strata-update.timer` wakes daily and refreshes weekly on AC; a notification
  tells administrators; Settings › Updates installs. Automatic security installs are
  opt-in. Details: [UPDATES.md](UPDATES.md).

---

## 11. Repository layout (target state)

```
README.md
docs/ARCHITECTURE.md, docs/DESIGN.md            Phase 1
build/                                          Phase 2: build-iso.sh, packages/, overlay/, hooks/, grub/
src/strata-prefetch/                            Phase 2
src/protocols/strata-shell-v1.xml               Phase 3
src/strata-wm/, src/strata-ctl/, src/libstrata/  Phase 3 (the probe is built in: strata-wm --probe)
src/strata-themegen/, theme/, data/, assets/    Phase 3 (engine + first outputs), Phase 6 (full third-party themes)
build/builder/                                  Phase 3: Debian 13 build chroot
src/strata-shell/, src/strata-lock/, src/strata-greet/        Phase 4
src/strata-settings/, src/strata-install/                     Phase 5
build/packages/apps.list, src/strata-shell/strata-iconcache.c   Phase 6
tests/run-all.sh, tests/reproducible.sh, src/strata-bench/   Phase 7 (tests/compositor, shell, settings, qemu from Phases 3-6)
packaging/debian/<component>/                   with each component
```

---

## 12. Licensing

| Component | License | Redistribution |
|---|---|---|
| Debian `main` packages | DFSG-free (GPL, LGPL, MIT, BSD, MPL…) | yes |
| Debian `non-free-firmware` | proprietary binary firmware, redistributable | yes, but **not open source** (T1) |
| wlroots, pixman, fcft, foot, libinput, Mesa | MIT | yes |
| greetd | GPL-3.0 | yes |
| GTK 3, GLib, ATK, Qt 6 | LGPL | yes |
| PipeWire / WirePlumber | MIT | yes |
| ConnMan, BlueZ, CUPS | GPL-2.0 / Apache-2.0 (CUPS) | yes |
| Lexend | SIL OFL 1.1 | yes; not packaged by Debian, so bundled unmodified in `assets/fonts/lexend/` with its licence, upstream commit and SHA-256 (package `strata-fonts`) |
| JetBrains Mono | SIL OFL 1.1 | yes (Debian `fonts-jetbrains-mono`) |
| `wlr-layer-shell-unstable-v1.xml` | MIT-style | yes; copied unmodified from Debian's wlroots 0.18.2 source (wlroots does not install it) |
| Firefox ESR | MPL-2.0 + Mozilla trademark policy | yes, as Debian's unmodified binary; we add only an enterprise `policies.json`, which Mozilla supports for deployments |
| **STRATA's own code** | proposed **GPL-3.0-or-later**; artwork and docs **CC BY-SA 4.0** | your decision; a LICENSE file is added in Phase 2 |

---

## 13. Requirement conflicts and proposed trade-offs

| # | Conflict | Proposed trade-off |
|---|---|---|
| T1 | "Only open-source licenses" vs. "firmware for old Wi-Fi chips": most Wi-Fi firmware is redistributable binary, not open source | Default ISO includes `non-free-firmware` (otherwise Intel 3945/4965/5xxx, Realtek and Ralink Wi-Fi do not work). A **`strata-free` ISO variant** without it is built by the same script (`--free`). The b43 firmware is never shipped, only fetched on demand. |
| T2 | Optional i686 vs. Debian 13 dropping i386 kernels | Experimental i686 build with a STRATA-built kernel on Debian's i386 userland (§1.3); no Firefox ESR there. |
| T3 | Screen reader vs. 250 MB idle budget | Orca + AT-SPI add ~90 MB. It is off by default and the budget applies with it off. On 1 GB machines the screen reader works, but leaves room for only one light app. |
| T4 | One unified theme vs. GTK 4/libadwaita apps | libadwaita accepts only colour overrides (no shapes, fonts, chamfers). We override its named colours so they match, and keep libadwaita apps out of the default set. |
| T5 | Speed on Core 2 / Atom vs. CPU vulnerability mitigations | Mitigations on by default (Meltdown/PTI hurts Core 2 syscall-heavy loads by 5–30 %). Settings › Performance offers "off" with a clear warning, password and reboot. |
| T6 | Fractional HiDPI vs. software rendering | With pixman, fractional scale is available but not auto-selected; integer scales are free, while non-integer scaling of non-scale-aware clients needs a CPU resample. |
| T7 | "Avoid needless disk writes" vs. persistent logs | Journal is in RAM by default; "Keep logs on disk" toggle in Settings › Performance; kernel crashes are still saved by `systemd-pstore`. |
| T8 | Lightweight browser vs. modern web | No modern-web browser fits a 1 GB machine comfortably; the web is the single biggest RAM consumer. Falkon by default (x86_64), Firefox ESR optional; tab unloading and a 128 MB cache cap; i686 uses a WebKitGTK browser. Phase 6 measured it: Falkon 190 MiB vs Firefox ESR 301 MiB for three tabs on 1 GB (APPS.md §2). |
| T9 | Lens "find files" vs. CPU/disk budget | No content indexer (Tracker/Baloo would break the idle CPU and disk-write budgets). The lens searches file *names* via plocate + recent files; full-text search is not offered. |
| T10 | Simple installer vs. every partitioning case | `strata-install` supports: erase disk, install into a chosen existing partition / free space, BIOS + UEFI, optional encryption (LUKS2 with PBKDF2, not Argon2, which would need too much RAM on 1 GB). It does **not** resize NTFS/other partitions; the guide points users to GParted Live. Calamares is the fallback if you need more. |
| T11 | No disk swap vs. hibernation | No swap file by default (saves HDD writes; zram covers memory pressure). Hibernation requires the optional swap file and is offered only when the installer creates one. |
| T12 | 60 fps animations vs. Atom/GMA with pixman at full screen | A full-screen 1366×768 composite costs ~8–12 ms on an Atom N270, so full-screen motion can't hold 60 fps there. Low-end tiers + runtime guard degrade it (DESIGN §7) instead of dropping frames. |
| T13 | Boot < 20 s on HDD vs. machines with slow firmware | Budget measured from bootloader hand-off; BIOS POST is outside our control. First boot (no prefetch data) allowed 25 s. |
| T14 | Proprietary Nvidia legacy drivers (340.xx) | Not supported (no Wayland, not redistributable as source); nouveau or pixman instead. |

---

## 14. What Phase 2 delivers next

`build/build-iso.sh` and its library scripts, package lists, the full system overlay (sysctl,
udev rules, zram, journald, TLP, ConnMan, earlyoom, greetd placeholder TTY login, GRUB
config), `strata-prefetch` in C with its systemd units, and QEMU commands that boot the ISO to a
TTY login on 1 GB and 2 GB with `-vga std` (no GPU acceleration).
