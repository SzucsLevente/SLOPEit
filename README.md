# STRATA

A fast, stable everyday Linux distribution for 2008-era computers (Core 2 Duo, Athlon 64 X2,
Atom; 1–2 GB RAM; old integrated graphics; spinning hard drives), with an original desktop
interface called **Cross-Section**.

> The screen is a geological cross-section of fixed layers, each with one meaning — the work you
> are doing, the things related to it, and the machine underneath — and a single lens that drills
> straight through all of them.

## Documents

| Document | Contents |
|---|---|
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | base system (Debian 13), Wayland/wlroots stack, RAM/boot/CPU/disk budgets, build strategy, licensing, trade-offs |
| [docs/BUILD.md](docs/BUILD.md) | how to build the ISO and test it in QEMU; Phase 2 measurements |
| [docs/DESKTOP.md](docs/DESKTOP.md) | compositor (`strata-wm`), `strata-ctl`, configuration, theme engine; Phase 3 measurements |
| [docs/SHELL.md](docs/SHELL.md) | shell (Spine, lens, strata, notifications), lock screen, login (greetd); Phase 4 measurements |
| [docs/SETTINGS.md](docs/SETTINGS.md) | Settings (15 pages), strata-admin, the polkit agent, display configuration; Phase 5 measurements |
| [docs/APPS.md](docs/APPS.md) | the application set and how it was measured, third-party theming, low-end mode, Phase 6 shell, accessibility and Settings additions |
| [docs/INSTALL.md](docs/INSTALL.md) | the installer: what it supports, scripted installs, install tests |
| [docs/UPDATES.md](docs/UPDATES.md) | how updates reach a machine (Debian and STRATA's signed repository), the one-time setup, publishing an update |
| [docs/TESTING.md](docs/TESTING.md) | every test and how to run it, the 0.7 release run, budgets against measurements, benchmarking a real machine (`strata-bench`), known limitations |
| [docs/DESIGN.md](docs/DESIGN.md) | Cross-Section concept, ASCII mockups, motion, colour/type tokens, low-end mode, accessibility, all keyboard shortcuts |

## Performance budgets

| Budget | Target | Design estimate | Measured in QEMU, 1 GB, no GPU ([TESTING.md](docs/TESTING.md) §3) |
|---|---|---|---|
| Idle RAM at desktop | < 250 MB | ~158 MB | 129 MiB installed, 147 MiB live |
| Boot to desktop (HDD, from bootloader) | < 20 s | ~12 s | not measurable: the test host emulates the CPU (65 s); run `strata-bench` on the machine |
| Idle CPU | ≈ 0 % | < 1 %, event-driven only | STRATA wakes 0.1 times/s, 0 kB written; all processes 0.45 % |
| UI animation | 60 fps or graceful degradation | FULL / LITE / STILL tiers + runtime guard | software rendering too slow for FULL, so STILL was chosen; when forced, frames paced to the display, none late |

## Quick start

```bash
sudo build/build-iso.sh
```

```bash
tests/qemu/boot-test.py build/out/strata-0.7-amd64-standard.iso --mem 1024 --desktop
```

```bash
tests/run-all.sh
```

Details, host requirements and options: [docs/BUILD.md](docs/BUILD.md); every test: [docs/TESTING.md](docs/TESTING.md). On a real machine, `strata-bench` measures each budget.

## Phases

| # | Phase | Status |
|---|---|---|
| 1 | Architecture, design concept, mockups, shortcuts | **done** |
| 2 | Base system: ISO build scripts, package lists, tuning, boots to TTY in a VM | **done** |
| 3 | Compositor (`strata-wm`) + theme engine | **done** |
| 4 | Shell: Spine, strata, command lens, notifications, lock screen, login | **done** |
| 5 | Settings app + installer | **done** |
| 6 | App selection, third-party theming, low-end mode | **done** |
| 7 | QEMU tests (1 GB / 2 GB, no GPU), benchmark script, known limitations | **done** |
