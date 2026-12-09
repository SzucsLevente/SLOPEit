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
| programs, 1 GB | `tests/qemu/apps-test.py ISO --mem 1024 --only …` | a hot-plugged USB stick (toast, DRIVE row), the compositor restarting a killed shell, every shipped program's window, memory, idle CPU and screenshot, no GTK theme errors, no OOM kills |

`tests/run-all.sh` runs all of the above in order and writes
`tests/out/run-all/summary.md`; `--headless-only` skips QEMU, `--only a,b`
picks suites, `--list` names them.

## 2. Release run (0.7)

RESULTS

## 3. Budgets

BUDGETS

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

LIMITATIONS
