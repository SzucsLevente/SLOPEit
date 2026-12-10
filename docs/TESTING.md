# STRATA testing, benchmark and known limitations (Phase 7)

This document lists every automated test, how to run them, the results of the
release run on version 0.7, how STRATA measures up against its budgets, how
to benchmark a real machine, and what STRATA does not do (yet).

## 1. What is tested

### 1.1 Headless suites

They run in the Debian 13 builder (`build/builder/builder.sh run …`) on a
virtual 1366×768 output with software rendering (pixman), real clients
(foot, Xwayland, GTK programs), typed input through a virtual keyboard
(`wtype`) and screenshots (`grim`). Two of them run a second time built with
AddressSanitizer and UndefinedBehaviorSanitizer.

| Suite | Script | Checks |
|---|---|---|
| compositor | `tests/compositor/headless-test.sh` | FILL, PAIR, floating windows, levels and pruning, Xwayland, theme reload, tier pinning, frame statistics (animations, compose time, no frames at idle), memory and idle CPU budgets, session lock (a locker that dies leaves the screen covered), clean exit |
| two screens | `tests/compositor/multihead-test.sh` | each screen shows its own level, asking for the other screen's level swaps them, a screen switched off and on keeps every window, sending windows between screens |
| shell | `tests/shell/headless-test.sh` | first-run card, the newest overlay gets the keys, lens math/units/commands/apps, app icons, notifications with icons, strata, help map, low-battery tier cap, close fade, slow keys, sticky keys (five Shift taps, latched Alt+Tab), shell memory and idle CPU, lock screen with real PAM, the compositor restarting a killed shell and its limit, greeter against a mock greetd |
| Settings and installer | `tests/settings/headless-test.sh` | strata-admin verbs and their refusals, output configuration from strata.conf, the shell following config changes, every Settings page, a second instance, Settings memory and idle CPU, every installer page against a stand-in backend |

### 1.2 QEMU tests

The ISO boots in QEMU with a Core 2 Duo CPU model, an i440FX chipset, an e1000
network card, a plain VGA frame buffer (no GPU acceleration) and the serial
console for control. The live session's greetd autologin starts the real
desktop on the virtual screen.

| Suite | Command | Checks |
|---|---|---|
| live desktop, 1 GB, BIOS | `tests/qemu/boot-test.py ISO --mem 1024 --desktop` | boot to login and desktop, failed units, memory, services, tuning state, a terminal through the compositor, a notification, strata-bench in the session |
| live desktop, 2 GB, UEFI | `… --mem 2048 --firmware uefi --desktop` | the same through OVMF |
| install, BIOS | `tests/qemu/install-test.py ISO --agent` | the polkit agent in the live session, erase-disk install, the installed system boots to the login screen, user, keyboard, host name, no live parts, no autologin, root locked, noatime, no failed units |
| install, UEFI + LUKS | `… --firmware uefi --encrypt --mem 2048` | the same, encrypted root unlocked at boot, ESP |
| install beside another system | `… --mode free` | installs into free space, the old partition stays |
| install, slow disk + benchmark | `… --hdd --bench` | boots the installed system from a disk throttled to 60 MB/s and 90 operations/s (a 2008 laptop drive), logs in automatically, runs strata-bench with program start-up |
| updates | `tests/updates-test.sh ISO` | on the ISO's root filesystem, against a local signed repository: the keyring package and update units install, apt verifies the signature and refuses a tampered index, every STRATA package is offered and counted, a signed non-STRATA package is never installed, automatic updates take STRATA's, the upgrade installs ([UPDATES.md](UPDATES.md) §5) |
| programs, 1 GB | `tests/qemu/apps-test.py ISO --mem 1024 --only …` | a hot-plugged USB stick (toast, DRIVE row), the compositor restarting a killed shell, every shipped program's window, memory, idle CPU and screenshot, no GTK theme errors, no OOM kills |

`tests/run-all.sh` runs all of the above in order and writes
`tests/out/run-all/summary.md`; `--headless-only` skips QEMU, `--only a,b`
picks suites, `--list` names them.

## 2. Release run (0.7)

`tests/run-all.sh` on `strata-0.7-amd64-standard.iso` (862 MiB), commit
24fbacc, 2026-12-09. The test host has no KVM, so QEMU emulates the CPU; the
host restarted 49 minutes in, and `--resume` ran the last two suites on the
same ISO.

| Suite | Result | Time | Notes |
|---|---|---|---|
| compositor | pass | 0 min 51 s | 22 checks |
| two screens | pass | 0 min 9 s | 14 checks |
| shell | pass | 0 min 55 s | 35 checks |
| shell, ASan + UBSan | pass | 0 min 56 s | 34 checks (the memory check is skipped: the sanitizer inflates memory) |
| Settings and installer | pass | 0 min 58 s | 27 checks |
| Settings and installer, ASan + UBSan | pass | 0 min 59 s | 26 checks (memory check skipped, as above) |
| live desktop, 1 GB, BIOS | pass | 4 min 35 s | 146.5 MiB in use with compositor, shell and a terminal |
| live desktop, 2 GB, UEFI | pass | 4 min 35 s | 170.7 MiB in use (more page cache kept with more RAM) |
| install, BIOS | pass | 12 min 7 s | 10 checks |
| install, UEFI + LUKS | pass | 10 min 55 s | 12 checks |
| install beside another system | pass | 9 min 33 s | 11 checks |
| install, slow disk + benchmark | pass | 14 min 14 s | 10 checks; strata-bench output in §3 |
| programs, 1 GB | pass | 11 min 54 s | 131.1 MiB at idle; nine programs, table in [APPS.md](APPS.md) §2 |

Total: 72 minutes of testing. Every suite passed.

### 2.1 Found and fixed by this phase's runs

| Found | Fix |
|---|---|
| Animations ran at 1808 frames per second on QEMU's display: a display without vblank events (virtual GPUs, and simpledrm or efifb on an old machine whose GPU has no working driver) finishes a page flip at once, and every flip asked for the next frame | the compositor never draws an animation frame sooner than one refresh period after the previous one (a timer, and early frame events are held back); 68–69 fps on QEMU's display, whose mode is above 60 Hz, and 59.5 fps on the 60 Hz test output. The compositor test and strata-bench now flag animations faster than the display |
| The first fix only paced the frames the compositor asked for itself: the DRM backend's own frame events still gave 139–197 fps (the headless test output, which ticks on its own, could not show this) | early frame events are deferred in the frame handler itself (second commit) |
| QEMU (the host's emulator, not STRATA) crashed once 1.2 s into the UEFI boot | `run-all.sh` retries a suite whose emulator crashed once, with single-threaded emulation, and says so in the summary |
| The host restarted during a run | `run-all.sh --resume` keeps the suites that passed on the same ISO |
| `build-iso.sh --out DIR` looked for STRATA's packages in DIR while `build-debs.sh` always wrote them to `build/out`: every build with `--out` failed (found by the reproducibility check) | `build-debs.sh --out`, passed on by `build-iso.sh` |
| Two builds of one commit gave different ISOs (§2.2) | fixed: initramfs, update stamps, AppStream cache |
| strata-bench counted the floppy drive as a disk, could not tell interrupt load from process load, called an unpaced 1800 fps "ok", and told live users that the first installed boot is slower | real disks only; CPU time charged to processes is shown next to the total; frame rates far above the display are "over"; boot notes match live and installed systems |

### 2.2 Reproducibility

`tests/reproducible.sh` builds the packages and the ISO twice from one commit
(same snapshot, same `SOURCE_DATE_EPOCH`) in separate directories and compares
them. Three rounds found four causes; each round's fix was checked by another
double build:

| Differed | Cause | Fix |
|---|---|---|
| `live/initrd.img` | the build ran chroot tools with an empty environment, dropping `SOURCE_DATE_EPOCH`; console-setup's initramfs hook compiles the keymap into a `mktemp` file whose random name is written into the image | the epoch is passed in; a hook (`zz-strata-reproducible`) gives the keymap a fixed name |
| `/etc/.updated`, `/var/.updated` | the build's wall-clock time | `SOURCE_DATE_EPOCH`, the time mksquashfs gives every file |
| the AppStream cache | libxmlb stores strings in the order the build host's filesystem lists files | not shipped: it was the C-locale cache, which en_US sessions never read; each user's first search builds one (§5.3) |
| `live/filesystem.size` | `du` counts the blocks the build host gave each directory | file sizes rounded to 4 KiB blocks |

Result on commit 5b9a2ff: all nine STRATA packages and the two ISO images
are **byte-identical** (SHA-256 `c99aea9b4805e4845abecc2e41ef1d9e72562499e0db625d8ad19963a6548f88`).

The release run above used the ISO built before these fixes. The fixed image
passed the live 1 GB boot and the UEFI + LUKS install again (the initramfs
change is on the unlock path); the last two fixes only remove a cache that
was not read and change a size note that nothing in the system reads.

## 3. Budgets

Measured by strata-bench inside the tests above: the installed system on the
throttled "2008 hard disk" at 1 GB (installed), the live system at 1 GB
(live). A figure is **valid** when emulating the CPU cannot change it.

| Budget | Target | Measured | Valid? |
|---|---|---|---|
| Idle RAM at the desktop | < 250 MB | installed 129 MiB; live 147 MiB with a terminal open (2 GB: 171 MiB). ARCHITECTURE.md §9.1 estimated 158 MB | **yes**: memory does not depend on CPU speed |
| Boot, bootloader to desktop, HDD | < 20 s | installed 65.1 s (kernel 17.9 s, userspace 37.7 s; slowest: console-setup 19.0 s, the disk device 14.3 s, tlp 8.3 s); live 95 s | **no**: QEMU without KVM runs the CPU 5–20× slower, and console-setup (compiling the keymap) is pure CPU work. strata-bench on real hardware decides (§4); the design estimate is 12 s (ARCHITECTURE.md §9.2) |
| Idle CPU | ≈ 0 | STRATA's processes wake 0.1 times a second (budget < 30) and wrote 0 kB to disk in 60 s; all processes together used 0.45 % of the CPU (connmand 140 ms a minute); the machine as a whole 4.3 %, the rest is interrupts | **partly**: wake-ups, disk writes and per-process time are valid; the 4.3 % total is the emulated timer and interrupt work of a CPU that is emulated, and must be measured on hardware |
| 60 fps or graceful degradation | FULL: 60 fps, 95 % of frames ≤ 18 ms; otherwise a lower tier | software rendering at 1280×800 took 27 ms for the probe frame, so AUTO chose STILL (no motion): graceful degradation working as designed. Forced to FULL: 68–69 fps, paced to the display, 95 % of frames composed in 16.0 ms (live) and 2.3 ms (installed), none late | **partly**: tier choice and pacing are valid; compose times on a real Core 2 Duo are expected to be lower than under emulation |
| Program start (installed, slow disk) | (no budget; ARCHITECTURE.md §7 compares) | terminal 1.3 s, Settings 8.0 s, files 2.8 s, editor 7.1 s, browser 22.3 s; memory 6–22 MiB each, browser 133 MiB | **no** for times, **yes** for memory |

## 4. Benchmarking a real machine

Every STRATA image has `strata-bench`. On the machine you want to measure:

1. Install STRATA (or boot the live system), log in, wait a minute, open
   nothing but a terminal (Super+Return).
2. Run `strata-bench` (about 2 minutes) or `strata-bench --apps` (also starts
   and closes the terminal, Settings, the file manager, the editor and the
   browser). `--quick` shortens the idle measurement to 15 s.
3. It prints each budget with `[ ok ]` or `[over]` and saves
   `~/strata-bench-DATE.txt` and `.json`.

What it measures and how:

| Figure | Source |
|---|---|
| boot | `systemd-analyze time` (firmware and loader on UEFI) and `$XDG_RUNTIME_DIR/strata-desktop-ready`, which the shell writes when it first draws the Spine, in seconds since kernel start |
| memory | `MemTotal − MemAvailable` with only the desktop open; the eight largest processes |
| idle CPU | `/proc/stat` over 60 s; CPU time per process in that window |
| STRATA wake-ups | voluntary context switches of strata-wm, strata-shell and the polkit agent per second (a wake-up is a voluntary switch out of sleep) |
| disk | sectors written to real disks (not zram) while idle |
| motion | the compositor's frame statistics (`strata-ctl stats`) over 12 level switches at FULL: frame rate, late frames, time to compose a frame (95th percentile); which tier AUTO chose and why |
| programs | time from the start request to the first window, and the drop in MemAvailable |

The first boot after installing is slower: the boot prefetcher learns which
files start-up reads and replays them from the second boot on.

## 5. Known limitations

Everything below is known, deliberate or measured; none of it is hidden in
the code. "Not done" items are listed with what doing them would cost.

### 5.1 Not verified on real hardware

| Item | Why |
|---|---|
| Boot time, animation frame rate and idle CPU on a real 2008 machine | the test host has no KVM: QEMU emulates the CPU, so boot takes 65 s (installed, slow disk) to 95 s (live) instead of the budgeted < 20 s and idle CPU includes the emulator's interrupt overhead. Memory figures are valid. `strata-bench` (§4) gives the real numbers on a real machine |
| Boot prefetch gain on an HDD | the live system runs from a squashfs image, where prefetch correctly does nothing; the throttled-disk install test is an upper bound with an emulated CPU |
| Bluetooth row, night light, Wi-Fi with real chips, suspend/resume, laptop lid and backlight, battery | QEMU has no Bluetooth adapter, gamma ramps, Wi-Fi, battery or backlight; these code paths are built but have not run (the battery tier cap is tested through the compositor's action, not a real battery) |
| GPU rendering (GLES2) on Intel GMA/X3100, Radeon, GeForce | every test runs with software rendering (pixman), the fallback for machines without a usable GPU; the GLES2 path is wlroots' own |

### 5.2 Not done

| Item | Cost or reason |
|---|---|
| The package publishing workflow has not run yet | it needs the signing key and the GitHub secret, which only the owner can create ([UPDATES.md](UPDATES.md) §3); everything it runs is tested locally. Machines installed from 0.7 or earlier images have no STRATA update source |
| Screen magnifier | a scaled re-render around the pointer on every frame: the most expensive thing STRATA could do on pixman, and it must be measured on Atom-class machines first. Text size (to 200 %), pointer size and high contrast are there |
| Screen reader for the shell's own surfaces (Spine, lens, strata) | Orca reads programs; the shell has no AT-SPI tree, which needs the at-spi2 bus in every session |
| Translations | the interface is English only; the code has no gettext markup yet |
| VPN in Settings | ConnMan's VPN plugins need agent dialogs; `connmanctl` works from a terminal |
| Touchscreens, drawing tablets, pointer constraints (games), input methods | not handled by the compositor |
| Images inside notifications (`image-data`) | the toast shows the sending program's icon instead |
| Removing a program installed from the Settings search | the search shows "installed"; `sudo apt remove` works |
| i686 (32-bit) build | the scripts exist; the PAE kernel build (1–3 h) and its tests were never run |
| Secure Boot | the installed system uses unsigned GRUB: Secure Boot must be off (machines of 2008 have none) |
| Resizing an existing partition in the installer | not planned (ARCHITECTURE.md T10): the installer points to GParted |
| Session choice in the greeter | by design: STRATA has one session |

### 5.3 Known behaviour

| Item | Detail |
|---|---|
| Theme changes reach foot and Qt programs at their next start | GTK 3 programs follow at once ([APPS.md](APPS.md) §3) |
| Qt programs (Falkon, qpdfview) | STRATA's colours and fonts with Qt's Fusion shapes (T23) |
| The ISO is 862 MiB | USB stick or DVD; it no longer fits a CD (T26) |
| The shell restarts at most 3 times a minute | after that the session stays without it; Super+Return still opens a terminal (T28) |
| Sticky keys do not latch Super | tapping Super opens the lens (T22) |
| Without a GPU, mpv uses `vo=wlshm` | CPU scaling instead of OpenGL on llvmpipe (T25) |
| Encrypted installs use LUKS2 with PBKDF2 | Argon2 would need too much RAM to unlock on 1 GB (T10) |
| Settings › Software builds its program index at the first search | the image ships no AppStream cache (§2.2); each user's first search builds one, 38 ms on the test host |
| Most Wi-Fi chips of the period need non-free firmware | the standard image includes it; the `free` variant does not (T1) |
