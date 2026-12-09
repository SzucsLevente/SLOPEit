# STRATA applications, third-party theming and low-end mode (Phase 6)

This document covers which programs ship with STRATA and why (chosen by
measurement on a 1 GB and a 2 GB machine), how programs that are not STRATA's
own get the STRATA look, what low-end mode changes, and the Phase 6 additions
to the shell, the compositor and Settings.

## 1. The application set

MEASUREMENTS_TABLE

The full list is `build/packages/apps.list`; the ISO build installs it with
`--no-install-recommends`, like everything else.

## 2. How they were measured

`tests/qemu/apps-test.py` boots a live ISO that has every candidate installed
(`build/build-iso.sh --extra-packages falkon,firefox-esr,evince,qpdfview,qt6ct
--suffix measure`), at 1024 and 2048 MiB, on QEMU's Core 2 Duo model with a
plain VGA frame buffer (no GPU acceleration). Once the desktop session is up it
hot-plugs a USB stick with the test files: three web pages (two articles with
images, one 2000-row table built by script), a six-page PDF, a 1600×1200 JPEG,
a 30 kB text file, a zip archive and a 20 s 854×480 H.264 clip.

Each program is started through the compositor (`strata-ctl exec`), so it runs
in its own systemd scope in `app.slice`, as when started from the lens. The
guest-side script (`tests/qemu/apps/measure.sh`) records:

| Figure | Meaning |
|---|---|
| window | time from the start request to the first window (software CPU emulation: several times slower than real hardware) |
| MemAvailable drop | what the whole system lost, shared libraries and caches included: the number that decides whether it fits |
| cgroup | the scope's `memory.current` (its own anonymous memory and the page cache charged to it) |
| PSS | summed proportional set size of the scope's processes |
| CPU | CPU time the scope used in 10 s after loading, doing nothing (mpv: playing) |

and a screenshot of each program for the theming check. Browsers open the
three pages as three tabs.

MEASUREMENTS_DETAIL

## 3. Third-party theming

One palette (`theme/palettes/*.toml`) is rendered by `strata-themegen` into
every toolkit's own format at login and on every theme change:

| Toolkit or program | Output | What it covers |
|---|---|---|
| GTK 3 | `~/.config/gtk-3.0/gtk.css` (complete theme over Adwaita), `settings.ini` | every widget class GTK 3 programs use: header bars, toolbars, menus, buttons (suggested, destructive, flat, linked), entries, spin buttons, lists and trees with a 3 px accent selection bar, column headers, sidebars, notebooks, popovers, tooltips, check boxes, radios, switches, sliders, progress bars, info bars, dialogs, the file chooser, scroll bars, client-side decorations, OSD |
| GTK 4 / libadwaita | `~/.config/gtk-4.0/gtk.css` | named colours only: libadwaita ignores themes (ARCHITECTURE.md T4), so no libadwaita program is in the default set |
| Qt 5/6 | `qt5ct`/`qt6ct` palette and fonts (`QT_QPA_PLATFORMTHEME=qt6ct`) | colours and fonts; shapes stay Fusion |
| foot | `~/.config/foot/foot.ini` | colours, font |
| mpv | `~/.config/mpv/mpv.conf`, `script-opts/osc.conf` | OSD and on-screen controller colours and font, `hwdec=auto-safe`, the `fast` profile in low-end mode |
| icons, pointer | `settings.ini`, `XCURSOR_*` | Adwaita icons (librsvg renders the SVGs), DMZ-White pointer at the chosen size |

**Running programs follow a theme change.** GTK 3 reloads its CSS only when
the theme *name* changes, so after writing the files `strata-themegen` sets
the GTK theme to a placeholder name and back through gsettings (a few
milliseconds; nothing else listens). Qt programs and foot pick up the change
when they next start; mpv on its next file.

## 4. Shell additions

**Application icons** (lens rows, window rows, toasts). The shell never loads
an image decoder: `/usr/libexec/strata/strata-iconcache`, a separate
short-lived process, renders every icon named by an installed `.desktop` file
(Adwaita, then hicolor, then `/usr/share/pixmaps`; exact size, then SVG, then
the nearest larger raster) into `~/.cache/strata/icons-SIZE.cache`: a sorted
index and premultiplied ARGB pixels. The shell maps it read-only (clean,
shared pages the kernel can drop) and draws with pixman. Loading gdk-pixbuf,
librsvg and the codecs in the shell would keep them (and librsvg's heap)
resident in a process that runs all session; with the helper, the shell's RSS
stays at 13.4 MB (headless test). The helper runs at
start and when the application list changes, and exits after a few `stat()`
calls when nothing did. The cache is rendered at the largest scale on screen,
so HiDPI icons are sharp.

**USB drives.** udev events only; UDisks2 is D-Bus-activated the first time a
drive is opened or ejected, so a session that never sees a stick never pays
for `udisksd`. A stick or card with a filesystem gets a toast with
`[ open ]` (mount through UDisks2, no password for the active session, then
open in the file manager) and a DRIVE row in the system stratum: Enter opens,
Del or a click on `[ eject ]` unmounts every filesystem of that disk and
powers it off. Disks with something mounted outside `/media` (the live USB
stick itself, disks in `/etc/fstab`) are not offered.

**Bluetooth row.** Shown when BlueZ runs with an adapter: on/off, and the
connected device. The shell watches for BlueZ's bus name without starting it.

**Live session.** The first-run card says "live system · Super, type
install", and after the card a toast offers `[ install STRATA ]`.

## 5. Low-end mode

Low-end mode is the visual mode LITE or STILL, or AUTO when the probe did not
choose FULL (DESIGN.md §7). Phase 6 extends it beyond STRATA's own drawing:

| Area | FULL | Low-end |
|---|---|---|
| GTK programs | animations on | `gtk-enable-animations=false`; Firefox follows it (`prefers-reduced-motion`) |
| mpv | default profile | `profile=fast` (no high-quality scaling) |
| window close | 150 ms fade and 16 px drop from a snapshot of the last frame | none |
| AUTO on battery ≤ 20 % | — | capped at LITE until the battery recovers |

Independent of the visual mode, by hardware (`strata-hwtune` at boot, the
session at login):

| Condition | Effect |
|---|---|
| weak CPU (single core or Atom class; zram uses lz4) | PipeWire quantum 1024 samples (21 ms) instead of 256: fewer wake-ups, no crackling on an N270 |
| RAM below 1.5 GB | QtWebEngine: at most 2 renderer processes and its low-end device mode; otherwise 4 |
| always | browser disk cache 128 MB (Firefox policies, QtWebEngine flags), Firefox: 2 content processes, tabs unloaded on low memory, session saved every 60 s instead of 15 s, VA-API decoding |

## 6. Accessibility additions

| Feature | Where | How |
|---|---|---|
| Sticky keys | compositor; Settings › Accessibility; Shift five times | Shift, Ctrl and Alt tapped alone latch for the next key; tapped twice they lock; a third time releases. Latches live in the seat's xkb state, so programs and STRATA's shortcuts both see them, and they carry from one keyboard to another. The Spine shows `S C A`: accent = latched, underlined = locked |
| Slow keys | compositor; Settings › Accessibility | a key counts only after it is held for 100–1500 ms (default 300); shorter presses are dropped. Modifiers are exempt |
| Night light | shell runs `wlsunset`; Settings › Display | from/until times, warmth 2500–5500 K, a 30-minute fade; the compositor already offers wlr-gamma-control |

**Sticky keys leave Super alone** (trade-off T22): tapping Super opens the lens,
and latching it would make that impossible. Every Super shortcut is also an
action the lens runs by name, so nothing is out of reach.

## 7. Settings › Software

The page now starts with **Find a program**: `appstreamcli search` over
Debian's AppStream catalogue (DEP-11, fetched by apt once the `appstream`
package is installed), desktop applications only, 15 results. Install runs
the new `strata-admin app-install PACKAGE` verb, which takes one well-formed
package name and refuses anything the catalogue does not list as a desktop
application: Settings can install any program, but not a library, a service
or a tool without a desktop entry. This replaces the planned separate
`strata-software` program and PackageKit (ARCHITECTURE.md §7): one short
`appstreamcli` process per search instead of a resident daemon.

The curated list below the search gained colour emoji, CJK fonts and the
Flatpak portal.

## 8. Trade-offs

TRADEOFFS

## 9. Tests

| Test | Result |
|---|---|
| `tests/shell/headless-test.sh` | 34/34: icon cache rendered, icons in lens and toast, battery cap, close fade with the compositor surviving, slow keys drop short presses and accept held ones, five Shift taps, latched Alt + Tab switches windows |
| `tests/settings/headless-test.sh` | 27/27 including the `app-install` argument checks |
| `tests/qemu/apps-test.py` | QEMU_SUMMARY |

## 10. Known gaps and Phase 6 TODO list

TODO_TABLE
