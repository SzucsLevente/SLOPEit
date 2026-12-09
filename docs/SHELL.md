# STRATA shell, lock screen and login (Phase 4)

This document covers the programs that draw the Cross-Section desktop around
`strata-wm`: the shell (`strata-shell`), the lock screen (`strata-lock`) and
the login screen (`strata-greet`). The design they implement is in
[DESIGN.md](DESIGN.md) §2–§3 and §10–§12; the compositor is in
[DESKTOP.md](DESKTOP.md).

## 1. Components

| Program / library | Language, toolkit | What it does |
|---|---|---|
| `src/libstrata-draw` | C, pixman + fcft | chamfered fills, 1 px lines, anti-aliased icons drawn as vectors, text; shared by the compositor (ridge) and all clients |
| `src/libstrata-ui` | C, wayland-client + xkbcommon + GLib | layer-shell and session-lock surfaces, double-buffered shared memory, HiDPI (`preferred_buffer_scale`), keyboard with repeat, pointer with cursor-shape; one GLib main loop for Wayland, D-Bus and timers |
| `strata-shell` | C | Spine, lens, context and system strata, notification daemon, toasts, help map, first-run card, idle lock |
| `strata-lock` | C, PAM | session lock (`ext-session-lock-v1`) |
| `strata-greet` | C | greetd greeter |

Everything is drawn on the CPU into shared memory; there is no toolkit and no
web engine. The shell is one process of about 14 MiB (measured, §8); a GTK 3
shell with the same surfaces would start at 40–60 MiB before it drew anything.

**Why one shell process.** The Spine, the lens and the strata share the same
state (windows, levels, notifications, battery, network); one process keeps
one copy of it and one Wayland connection, and the surfaces that are closed
cost nothing (their buffers are freed).

## 2. The Spine

A layer-shell surface on the left edge of the primary output (top layer,
exclusive zone = its width, so windows tile to its right). 36 px wide, 28 px
in compact mode (outputs under 700 logical pixels high, e.g. 1024×600
netbooks), wider when the text size is raised.

| Area (top to bottom) | Shows | Click | Scroll |
|---|---|---|---|
| lens | lens icon, accent while open | open/close the lens | — |
| context | window count on this level | context stratum | — |
| levels | `▸1 ·2 ·3`: current in accent, attention in amber | go to level | level up/down |
| `+` | — | new level | — |
| network | signal bars / wired / offline (red) | system stratum | — |
| sound | speaker; fills as a bar while the volume changes (OSD) | system stratum, middle-click mutes | volume |
| battery | percent; amber ≤ 20 %, red ≤ 8 %, accent while charging | system stratum | — |
| notifications | dot + unread count (red if one is critical) or the DND icon | notification list | — |
| clock | `HH` / `MM` | calendar and power row | — |

A readout whose service is missing is hidden, not shown as an error: no
battery on a desktop, no ConnMan, no PipeWire (`wpctl`).

## 3. The lens

`Super` (tap), `Super+Space` or `Alt+Space` opens it at the top centre; one
line searches everything. Empty, it shows an index: pinned apps, recent files,
app categories, a summary of windows, and the session rows.

| Prefix | Scope | Example |
|---|---|---|
| (none) | everything | `fire` → Firefox, a window titled "fire…", files named fire… |
| `=` | calculator and units | `= 2^10 + 3*4` → 1036 (≈ 0x40C); `= 12 km to mi`; `= 15 % of 80`; `= 255 to hex` |
| `>` | run a command | `> sudo apt update` (terminal programs open in foot) |
| `/` or `~` | files (plocate, home and recent files first) | `/report.odt` |
| `@` | windows on all levels | `@mail` |
| `#` | settings and quick toggles | `# contrast`, `# visual mode` |
| `?` | the shortcut map | |

Other scopes come from key bindings: clipboard history (`Super+V`), commands
(`Alt+F2`), processes (`Super+Shift+Esc`, kill with Enter), session menu
(`Ctrl+Alt+Del`), screenshots (`Print`: screen, area with slurp, window, to
file or clipboard), display modes (`Super+P`: mirror, extend, single).

| Key | Effect |
|---|---|
| ↑ ↓, Ctrl+P / Ctrl+N | select |
| Enter | the row's main action (open, focus, copy, run) |
| Shift+Enter | the alternative action (open the containing folder, open in a terminal, …) |
| → / ← | all actions of a row / back |
| Alt+1 … Alt+9 | the n-th row |
| Tab / Shift+Tab | next / previous scope |
| Ctrl+C | copy the selected row's text |
| Esc | clear the line; Esc again closes |

Ranking: a match at the start of a name scores highest, then at the start of
a word, then anywhere, then as a subsequence (`ffx` finds Firefox); plus
frecency: what you pick often and recently rises. Frecency is stored in
`~/.local/state/strata/lens.frecency`, at most once a minute.

**Privacy.** Clipboard history is text only, at most 20 entries, kept in
memory and never written to disk. The web-search row is always last, never
pre-selected, and not shown when the network is known to be offline; the
address is `[lens] web-search` (DuckDuckGo by default).

**File search on old disks.** plocate answers from its index in a few
milliseconds without touching the disk tree; the query runs asynchronously,
150 ms after the last key, so typing never waits for it. The cost is
plocate's daily `updatedb` scan, which runs at idle I/O priority
(trade-off T16 below).

## 4. The strata

| Stratum | Key | Contents |
|---|---|---|
| Context | `Super+C`, Alt+Tab shows it in switching mode | windows on this level (then others), levels with names (F2 renames), recent files, clipboard; Delete closes a window, Shift+digit sends it to a level |
| System | `Super+S`; `Super+N` opens it at the notifications | Wi-Fi on/off and networks (ConnMan), volume and brightness sliders, Do Not Disturb, visual mode (Auto/Full/Lite/Still), notification history, battery and date, month calendar, lock / sleep / log out / restart / shut down |

Both are keyboard-complete (arrows, Tab between sections, Enter, Esc) and
clickable. Brightness changes go through logind (`SetBrightness`), so no
setuid helper or udev rule is needed.

## 5. Notifications

`strata-shell` owns `org.freedesktop.Notifications`, so `notify-send`,
GLib/GTK/Qt applications and browsers notify without anything else running.

| Feature | Behaviour |
|---|---|
| Capabilities | `body`, `actions`, `persistence` (no images, no sounds, no body markup: markup is stripped to text) |
| Toasts | bottom-left next to the Spine, at most 3, newest at the bottom; slide in from the Spine in FULL/LITE, appear in STILL |
| Expiry | 5 s (low urgency 4 s); critical never expires; the app's own timeout is honoured |
| Do Not Disturb | toasts are suppressed except critical ones; everything still goes to the history |
| History | 50 entries in the system stratum; Delete dismisses one, "clear all" (or `Super+Shift+N`) all |
| Actions | buttons on the toast and in the history; `ActionInvoked` then `NotificationClosed` (reason 2) |

## 6. Help map and first run

`Super+/` (or `Super+F1`, or `?` in the lens) covers the screen with every
shortcut grouped in cards, and labels the Spine areas in place. Any key or
click closes it. The cards pack into as many columns as fit, so the whole
map fits 1024×600.

On the first login a card shows the three rules of DESIGN.md §1.2, one at a
time (Enter = next, Esc = skip); the Spine area each rule talks about is
outlined in accent while it is read. Afterwards a toast says once which
visual mode the compositor picked and why (DESIGN.md §12). The card is
remembered in `~/.local/state/strata/first-run`.

## 7. Lock screen and login

### 7.1 strata-lock

| Event | Effect |
|---|---|
| `Super+L`, the lens/system "Lock" row | `strata-wm` starts `[session] lock` (`strata-lock`) |
| no input for `[session] lock-after` minutes (default 10, 0 = never) | the shell locks, via `ext-idle-notify-v1`; video players that inhibit idle hold it back |
| suspend from anywhere, lid closed | the shell locks on logind's `PrepareForSleep`, so the machine wakes up locked |
| `loginctl lock-session` | the shell locks on logind's `Lock` signal |

The screen (DESIGN.md §3.11): clock, date, a field that is the same component
as the lens input, the user, caps-lock state (amber when on) and keyboard
layout, network and battery, and sleep / restart / shut down (keyboard: Tab).
A wrong password turns the field red and counts the attempts.

PAM runs on a worker thread with the service `/etc/pam.d/strata-lock`
(`common-auth` + `common-account`): pam_unix waits about 2 s after a wrong
password, and the clock and caps-lock hint keep updating meanwhile. The typed
password lives in memory locked with `mlock` and is wiped with
`explicit_bzero` as soon as PAM has it.

If `strata-lock` crashes or is killed, the compositor keeps the outputs
locked and black and starts it again (tested in Phase 3).

### 7.2 Login: greetd + strata-greet

```
greetd (vt1) ── runs as _greetd ──> strata-wm --greeter ──> strata-greet
                                       (no key bindings,       │ greetd IPC: create_session,
                                        no shell, no Xwayland)  │ answer PAM prompts,
                                                                ▼ start_session
greetd <────────── strata-greet exits, strata-wm exits ── "strata-session" as the user
```

**Why the greeter runs inside `strata-wm --greeter`.** It reuses the same
renderer choice, output handling and theme as the session, so the login
screen looks and behaves like the desktop on the same hardware, and costs no
second compositor to install. In greeter mode no binding can start a program
(the session is not yet anyone's), VT switching still works, and the
compositor exits when the greeter does.

The greeter lists people (UID 1000–59999 with a login shell) as lens rows
(↑ ↓ or click), remembers the last one, answers greetd's PAM prompts in order
(an extra prompt such as a one-time code is asked in the same field), and
shows PAM's info and error messages. With no listed users it asks for a user
name first.

| File | Package | Purpose |
|---|---|---|
| `/etc/greetd/strata.toml` | strata-greet | vt 1, `default_session = strata-wm --greeter` as `_greetd` |
| `/usr/lib/systemd/system/greetd.service.d/strata.conf` | strata-greet | greetd reads `strata.toml` (greetd's own `config.toml` stays untouched), takes VT 1 from getty@tty1, and is not started when the kernel command line has `strata.text` |
| `/etc/pam.d/strata-lock` | strata-shell | lock-screen PAM service |
| `[greeter] session` in strata.conf | strata-wm | command started after login (default `strata-session`) |

The live ISO appends an `[initial_session]` to `strata.toml` that logs the
`strata` user in without a prompt; the installer (Phase 5) removes it.
The GRUB entry "text console only" (`strata.text`) still gives a plain text
login.

## 8. Phase 4 results (2026-12-08)

| Measurement | Result |
|---|---|
| Compiler warnings (warning level 2, `-Wformat=2`) | 0 |
| AddressSanitizer + UBSan run of the shell, lock and greeter tests | no reports |
| Headless test `tests/shell/headless-test.sh` | 22/22 passed |
| `strata-shell` RSS, two windows, 3 notifications, after opening every surface | 14.2 MiB |
| `strata-shell` idle CPU over 10 s | 0 ticks |
| `strata-lock` | wrong password keeps the lock, right one unlocks (real PAM conversation via pam_exec) |
| `strata-greet` against a greetd protocol mock | info + secret prompts answered, wrong password cancels, right one starts `strata-session`, compositor exits |
| Live ISO in QEMU (1 GB, BIOS, no GPU): memory in use with compositor + shell + terminal | **131.3 MiB** (Phase 3 without the shell: 121.9 MiB) |

### 8.1 Live ISO in QEMU

`tests/qemu/boot-test.py build/out/strata-0.4-amd64-standard.iso --mem 1024 --desktop`
(TCG software emulation, Core 2 Duo model, SeaBIOS, `-vga std`):

| Measurement | Result |
|---|---|
| greetd → `initial_session` → `strata-session` | Wayland socket ready when the serial login finished; desktop running |
| Renderer / visual tier | pixman (bochs-drm has no render node) / STILL (967 MB RAM, 27 ms per emulated frame) |
| RSS (anonymous) | strata-wm 24.1 MiB (2.9 MiB), strata-shell 15.7 MiB (1.8 MiB), foot 17.1 MiB (2.0 MiB) |
| Memory in use, serial login only / with the desktop | 116.6 MiB / 131.3 MiB |
| Failed units | none |
| ISO size | 603 MiB |

The first run of this test found a real problem: Debian's greetd unit
expects VT 7, and live-config's getty autologin on tty1 took VT 1 from
greetd's live session, so the login screen appeared instead. The STRATA
drop-in now orders greetd after getty@tty1 and conflicts with it (the usual
display-manager arrangement). That run also showed the login screen itself
working on the real boot path (DRM, logind seat access as `_greetd`, network
readout).

The probe that sends a notification inside the guest had an argument-order
bug in that run (`busctl` read `-1` as an option); it is fixed in the test.
Notifications are covered by the headless test.

Screen: `tests/out/boot-strata-0.4-amd64-standard-bios-1024m.desktop.png`
(not committed; produced by the test): Spine, the lens index over a
terminal, and the first-run card underneath.

## 9. Tests

| Test | Where | What it checks |
|---|---|---|
| `tests/shell/headless-test.sh` | Debian 13 builder, headless wlroots, pixman, 1366×768 and 1024×600 | 22 checks: shell start and D-Bus name, first-run card, lens math + copy, units, `>` command, app launch, notifications, context/system/help, shell RSS and idle CPU, lock with a wrong and a right password, greeter flow against `tests/shell/greetd-mock.py`; screenshots in `tests/out/phase4/` |
| `tests/qemu/boot-test.py --desktop` | QEMU, no KVM | greetd autologin starts the session, the shell runs, a notification is sent and the lens opens; memory measured, screen captured |

```bash
sudo build/builder/builder.sh run /src/tests/shell/headless-test.sh
```

```bash
sudo build/builder/builder.sh run env SAN=1 /src/tests/shell/headless-test.sh
```

The lock test uses a PAM service selected with `STRATA_LOCK_PAM_SERVICE`
(test only; the real service checks the user's password), and the greeter
test bind-mounts a passwd file with two people; both changes exist only in
the test's mount namespace.

## 10. Trade-offs

| # | Requirement | Cost | Decision |
|---|---|---|---|
| T15 | "learnable in 5 minutes": a first-run card and a full shortcut map | a few kB of code; the card is shown once | done; both are skippable and the map is one key away |
| T16 | file search in the lens | plocate's daily `updatedb` reads directory metadata on an HDD (seconds to a minute, idle I/O class) | keep plocate; results stay instant and typing never touches the disk. Settings › Performance › File search index turns it off |
| T17 | notifications from every app | the history is kept in RAM (50 entries, < 50 kB) | no persistence across logins; nothing written to disk |
| T18 | icons in the lens | an icon theme and SVG rendering would add ~10 MiB of RAM and disk I/O at first open | done in Phase 6 without that cost: `strata-iconcache` renders the icons once into a file the shell maps read-only (docs/APPS.md §4) |

## 11. Known gaps and Phase 4 TODO list

| Item | Planned |
|---|---|
| App icons in the lens and toasts (needs the icon theme and a small PNG cache) | **done in Phase 6** ([APPS.md](APPS.md) §4) |
| polkit authentication agent (apps asking for administrator rights currently get "not authorized"; `sudo` in a terminal works) | **done in Phase 5** ([SETTINGS.md](SETTINGS.md) §4) |
| Secured Wi-Fi networks need their password once in Settings; the system stratum connects to open and already-known networks | **done in Phase 5**: the system stratum opens Settings, which asks as ConnMan's agent |
| Settings rows in the lens open `strata-settings`, which arrives in Phase 5 (until then a notice says so) | **done in Phase 5** |
| Accessibility tree (AT-SPI) for the shell's own surfaces; Orca reads apps, not the Spine or the lens yet | known limitation ([TESTING.md](TESTING.md) §5.2) |
| USB drive notifications and automount (udisks2) | **done in Phase 6** (open on request, not automount) |
| Bluetooth row in the system stratum | **done in Phase 6** |
| Window close animation (carried over from Phase 3) | **done in Phase 6** |
| Media keys for play/pause/next use `playerctl`, which is not installed yet | **done in Phase 6** (playerctl is in the image) |
| Clock format is always 24 h; the locale's 12 h format is not followed | **done in Phase 5** (`[clock] format`) |
| Greeter: one session type (STRATA); no session chooser | by design; documented |
