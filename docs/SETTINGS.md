# STRATA Settings, administration and polkit (Phase 5)

Settings is one GTK 3 window with fifteen numbered pages ([DESIGN.md](DESIGN.md)
§3.9–3.10). This document covers it, the root helper behind its system
changes (`strata-admin`), the polkit agent that asks for administrator
passwords, and the configuration files they write. The installer is in
[INSTALL.md](INSTALL.md).

## 1. Components

| Program | Language | Runs as | Role |
|---|---|---|---|
| `strata-settings` | C, GTK 3 | the user | the window; one instance (a second `strata-settings --page X` goes to the running one) |
| `/usr/libexec/strata/strata-admin` | POSIX sh | root, via `pkexec` | the system changes Settings makes, as a fixed list of verbs |
| `/usr/libexec/strata/strata-polkit-agent` | C, libstrata-ui | the user, started with the session | asks for the administrator password for any program (pkexec, timedated, hostnamed, CUPS…) |
| `strata-wm` | — | — | applies `[output:NAME]`, keyboard, pointer and cursor settings on `strata-ctl reload` |
| `strata-shell` | — | — | follows `~/.config/strata/strata.conf` itself (theme, text size, clock format, lock delay) |

**Why GTK 3 for Settings when the shell has no toolkit.** Settings has forms,
lists, sliders, text entry with input methods and accessibility: GTK 3 is
already on disk for third-party programs, renders on the CPU with cairo, and
Settings only costs memory while it is open (44 MiB measured, §6). The shell
is open all the time, so it stays toolkit-free.

## 2. Pages

| # | Page | Backend | What it changes |
|---|---|---|---|
| 01 | Network | ConnMan D-Bus | Wi-Fi on/off, networks (connect, disconnect, forget), hidden networks, airplane mode, wired, connection details. Settings is ConnMan's agent while it runs: it asks for Wi-Fi passwords and opens captive-portal pages |
| 02 | Bluetooth | BlueZ D-Bus | on/off, visibility, paired devices (connect, disconnect, remove), nearby devices (pair), pairing agent (PIN, passkey, number comparison). Offers to install BlueZ when missing |
| 03 | Display | `wlr-randr --json` → `[output:NAME]` | per screen: on/off, resolution, scale, rotation, position (left/right/above/below/same picture). Apply asks "keep?" and reverts by itself after 15 s |
| 04 | Sound | `wpctl` (PipeWire) | output and input device, volume (to 150 %), mute. Offers to install PipeWire when missing |
| 05 | Appearance | `[appearance]` + strata-themegen | theme (Basalt, Chalk, Basalt High Contrast), accent, text size, pointer size |
| 06 | Performance | `[performance]`, strata-admin | visual mode (AUTO/FULL/LITE/STILL) with what AUTO detected, reduce motion, zram figures, boot prefetch, logs on disk, file search index, CPU mitigations (with a warning; needs a restart), last boot time, memory, load |
| 07 | Keyboard & mouse | `[keyboard]`, `[pointer]`, `keys.conf` | layout and variant (from xkb's rule list), second layout and its switch key, Caps Lock behaviour, repeat delay and rate, pointer speed, tap to click, natural scrolling, every shortcut (press or type a new one; remove; reset all) |
| 08 | Accessibility | `[appearance]`, `[accessibility]` | high contrast, text size, pointer size, screen reader (Orca; offers to install it), reduce motion |
| 09 | Power | `[session]`, strata-admin (logind) | battery charge and wear, lock delay, lid and power-button actions |
| 10 | Printers | CUPS via strata-admin | printers with state, test page, default, remove; add a printer (network IPP Everywhere/AirPrint, USB) driverless. Offers to install CUPS |
| 11 | Users | PAM, strata-admin, hostnamed | your password (PAM `passwd`, no root needed), login without the password screen, other people (add, administrator or standard, reset password, remove with or without files), computer name |
| 12 | Updates | apt via strata-admin | last check, available updates, check now, install with progress, automatic security updates (unattended-upgrades, off by default) |
| 13 | Software | apt via strata-admin, `software.list` | optional system parts (sound, Bluetooth, printing and drivers, screen reader, Flatpak + Flathub) and a few large programs |
| 14 | Date & time | timedated, ConnMan Clock | time zone (type a city), automatic time (NTP through ConnMan), set by hand, clock format (as the language does, 24 h, 12 h) |
| 15 | About | /proc, lspci, strata-ctl | system, Debian base, kernel, processor, memory, graphics, renderer and visual mode, disk, boot mode; copy a system report |

Search (`Ctrl+F`, or just start typing) finds pages by name and keywords and
rows by their label; Enter jumps to the row and highlights it. Typing a page
number outside a text field jumps there (`0` `6` → Performance).

## 3. strata-admin

`pkexec /usr/libexec/strata/strata-admin VERB ARGS`, polkit action
`org.strata.admin` (`auth_admin_keep`: one password for a few minutes of
changes). Passwords go on standard input, never on the command line.

| Verb | Effect |
|---|---|
| `prefetch on\|off` | enable/disable `strata-prefetch.service` |
| `file-index on\|off` | enable/disable `plocate-updatedb.timer` (file search in the lens) |
| `journal disk\|ram` | `/etc/systemd/journald.conf.d/95-strata-storage.conf` (`Storage=persistent`), restart journald |
| `mitigations on\|off` | `/etc/default/grub.d/91-strata-mitigations.cfg` (`mitigations=off`), `update-grub` |
| `power LID POWERKEY` | `/etc/systemd/logind.conf.d/90-strata.conf`, logind re-reads it (SIGHUP) |
| `user-add LOGIN FULLNAME admin\|standard` | `useradd`, desktop groups, `sudo` for administrators, password from stdin |
| `user-del LOGIN keep-home\|remove-home` | `userdel`; refuses system accounts and the caller's own account |
| `user-admin LOGIN on\|off` | `sudo` group; refuses to demote the caller |
| `user-password LOGIN` | `chpasswd` from stdin |
| `autologin LOGIN\|off` | the `[initial_session]` of `/etc/greetd/strata.toml` |
| `hostname NAME` | `/etc/hostname`, the `127.0.1.1` line of `/etc/hosts`, the running name |
| `apt-update`, `apt-upgrade` | non-interactive, with apt's status lines for the progress bar |
| `apt-install PKG…`, `apt-remove PKG…` | only packages listed in `/usr/share/strata/software.list` |
| `flathub on\|off` | the system-wide Flathub remote |
| `security-updates on\|off` | `unattended-upgrades` and `/etc/apt/apt.conf.d/20auto-upgrades` |
| `printer-devices`, `printer-add NAME URI`, `printer-remove NAME`, `printer-default NAME` | CUPS (`lpinfo`, `lpadmin -m everywhere`) |

**Why a verb list and not "run this as root".** A polkit approval then grants
exactly one known operation with checked arguments. A compromised Settings
process (or anything that can talk to pkexec as the user) cannot turn one
password prompt into an arbitrary root command.

Time zone, time and computer name changes that systemd services offer go to
those services directly (`timedated`, `hostnamed`); they ask polkit themselves.

## 4. The polkit agent

`strata-polkit-agent` registers with polkit for the login session
(`XDG_SESSION_ID`) when the session starts (`[session] agents` in
strata.conf, started by strata-wm). A request shows one card over the desktop:
what is being asked, whose password (↑ ↓ when several administrators could
answer; your own account is preselected), the field, the error after a wrong
password. Requests queue ("1 of 2"). The password goes only to polkit's
setuid helper through `PolkitAgentSession`; the agent never checks it and
wipes it after sending. It logs each request and its outcome to the session
log, and registers again if polkitd restarts (polkitd forgets its agents).
Measured cost: 10.0 MiB RSS, 1.7 MiB of it private (§6).

On the live system, live-config writes a polkit rule at boot
(`sudo_on_live.rules`) that lets the live user act without a password, like
its sudo rule. It is not part of the image, so installed systems never have
it.

## 5. Configuration written by Phase 5

| Key | Written by | Read by |
|---|---|---|
| `[output:NAME] enabled, mode (WxH@Hz), scale, transform (normal/90/180/270), position (X,Y)` | Display | strata-wm at hot-plug and on reload; never switches the last screen off |
| `[appearance] cursor-size` (16–96) | Appearance, Accessibility | strata-wm (live), strata-themegen (GTK `gtk-cursor-theme-size`), new programs (`XCURSOR_SIZE`) |
| `[clock] format = auto\|24h\|12h` | Date & time | shell (Spine, system panel), lock screen, greeter; `auto` follows LC_TIME |
| `[accessibility] screen-reader` | Accessibility | shell (starts Orca at login) |
| `[session] agents` | defaults | strata-wm (session helpers; default: the polkit agent) |
| `/etc/strata/strata.conf` | installer | every STRATA program: a system layer between the packaged defaults and the person's file |
| `~/.config/strata/keys.conf [bindings]` | Keyboard & mouse | strata-wm on reload |

The compositor now also re-applies pointer settings (speed, tap, scrolling)
to connected devices on reload, not only to newly plugged ones.

## 6. Results (2026-12-09)

| Measurement | Result |
|---|---|
| Compiler warnings | 0 |
| AddressSanitizer + UBSan run of the Phase 5 test (compositor, shell, Settings, installer window) | no reports |
| `tests/settings/headless-test.sh` (strata-admin verbs, per-output config, shell following strata.conf, Settings, installer window) | 28/28 passed |
| `tests/shell/headless-test.sh` (Phase 4, re-run on Phase 5 code, plus a focus check) | 23/23 passed |
| strata-settings RSS, after visiting all 15 pages | 44 MiB (ARCHITECTURE.md estimated 35 MB) |
| strata-settings idle CPU | 0 ticks in 5 s |
| strata-polkit-agent (live session, QEMU) | 10.0 MiB RSS, 1.7 MiB private; a pkexec request from the desktop showed the card, the typed password was accepted |

## 7. Trade-offs

| # | Requirement | Cost | Decision |
|---|---|---|---|
| T19 | Settings in GTK 3 | 44 MiB while open, about 9 MiB more than estimated | accepted: it is closed most of the time; the toolkit-free alternative would be weeks of widget work |
| T20 | a polkit agent for every session | 1.7 MiB private memory (10 MiB RSS, mostly shared libraries) | needed for any administrator prompt; it draws only when asked |
| T21 | optional parts (sound, Bluetooth, printing) installed on demand | a network connection and a minute when first needed | keeps their daemons' memory off machines that do not use them; the 1 GB budget matters more |
