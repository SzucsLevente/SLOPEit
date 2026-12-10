# STRATA applications, third-party theming and low-end mode (Phase 6)

This document covers which programs ship with STRATA and why (chosen by
measurement on a 1 GB and a 2 GB machine), how programs that are not STRATA's
own get the STRATA look, what low-end mode changes, and the Phase 6 additions
to the shell, the compositor and Settings.

## 1. The application set

| Role | Program | Toolkit | MemAvailable cost, 1 GB machine | Why this one |
|---|---|---|---|---|
| Files | PCManFM | GTK 3 | 14 MiB | the lightest full file manager; volumes come from the shell, so no gvfs daemons |
| Text | Mousepad | GTK 3 | 19 MiB | plain editor with tabs and search; nothing resident |
| Images | Ristretto | GTK 3 | 26 MiB (a 1600×1200 photo open) | fast thumbnails, no library database |
| Archives | Xarchiver + 7-Zip | GTK 3 | 11 MiB | one window for zip, 7z, tar.*, rar (listing) |
| Video, music | mpv | own OSC | 43 MiB without a GPU (`vo=wlshm`), 102 MiB with OpenGL on llvmpipe | smallest player; every player carries ffmpeg anyway |
| **Web** | **Falkon** | Qt 6, QtWebEngine | **190 MiB** (three tabs) | 37 % less than Firefox ESR (301 MiB), 7 processes instead of 13, a seventh of the idle CPU |
| **PDF** | **qpdfview** | Qt 6 | 37 MiB | same memory as Evince (33 MiB); 8 MB on disk next to Falkon's Qt instead of 117 MB |
| Terminal | foot | none | 9 MiB | (Phase 3) |
| Settings | strata-settings | GTK 3 | 16 MiB | (Phase 5) |

Firefox ESR, LibreOffice, GIMP, Orca, Flatpak, CJK fonts and colour emoji
are one click away in Settings › Software; any other desktop program in
Debian is found by the search on the same page (§7).

Default programs per file type are fixed in `/etc/xdg/mimeapps.list`
(Falkon also claims images and Mousepad HTML; without the file `xdg-open`
picks whichever comes first).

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

### Results

Desktop session alone, after start-up has settled: **137.0 MiB** in use at
1 GB (159.9 MiB at 2 GB: the kernel keeps more per-zone reserves and
caches). That included `udisksd` (14 MB), which Debian enables at boot;
STRATA now disables the service and lets D-Bus start it on first use (§4).
The final 0.6 image measures **132.4 MiB** idle at 1 GB, without `udisksd`.

| Program | First window, 1 GB | MemAvailable drop, 1 GB | 2 GB | PSS | cgroup peak | CPU in 10 s idle |
|---|---|---|---|---|---|---|
| foot | 1.4 s | 9 MiB | 9 MiB | 12 MiB | 14 MiB | 0 |
| strata-settings | 5.9 s | 16 MiB | 15 MiB | 32 MiB | 50 MiB | 0 |
| PCManFM | 3.8 s | 14 MiB | 15 MiB | 33 MiB | 48 MiB | 0 |
| Mousepad | 6.1 s | 19 MiB | 22 MiB | 35 MiB | 40 MiB | 0 |
| Ristretto | 3.7 s | 26 MiB | 26 MiB | 44 MiB | 34 MiB | 0 |
| Xarchiver | 5.0 s | 11 MiB | 11 MiB | 30 MiB | 28 MiB | 9 ms |
| mpv, default output (OpenGL on llvmpipe) | 14.3 s | 102 MiB | 102 MiB | 190 MiB | 350 MiB | playing: 17.6 s (both cores) |
| mpv, `vo=wlshm` | 5.0 s (2 GB) | — | 43 MiB | 77 MiB | 48 MiB | playing: 18.2 s (both cores) |
| Evince | 6.1 s | 33 MiB | 37 MiB | 60 MiB | 62 MiB | 0 |
| qpdfview | 6.0 s | 37 MiB | 36 MiB | 50 MiB | 66 MiB | 0 |
| Falkon, 3 tabs | 15.7 s | **190 MiB** | 201 MiB | 369 MiB | 407 MiB | 236 ms |
| Firefox ESR 140, 3 tabs | 34.3 s | 301 MiB | 278 MiB | 502 MiB | 701 MiB | 1767 ms (13.7 s at 2 GB) |

Times are under software CPU emulation (no KVM on the test host) and are
several times what a real Core 2 Duo takes; compare them with each other
only. The CPU column for mpv is decoding and scaling a 25 fps clip on an
emulated CPU, which saturates it either way; the memory difference is what
`vo=wlshm` changes.

**What 1 GB holds.** Idle desktop (132 MiB) + Falkon with three tabs
(192) + Mousepad (19) + PCManFM (14) ≈ 357 MiB of 990 MiB, with zram behind
it: by the end of the 1 GB run, after every program above had run, zram held
23 MB and no program had been killed. Firefox ESR also fits, with less room
for a second program.

**The final image** (0.6, with these choices) repeated the run at 1 GB for the
programs it ships: foot 5 MiB, PCManFM 14, Mousepad 19, Ristretto 24, mpv 44
(`vo=wlshm` chosen by `strata-themegen` from `mpv.conf`, no GPU), qpdfview 36,
Falkon 192 MiB; zram ended at 5 MB, nothing killed.

**Theming check.** Every screenshot (`tests/out/apps/*/`) shows the STRATA
palette: GTK 3 programs fully, Qt programs (Falkon, qpdfview) in STRATA's
colours and fonts over Fusion shapes. The journal had no GTK theme parsing
errors and no GTK warnings. The USB stick plugged in mid-session produced the
drive toast and the DRIVE row (`01-usb-toast.png`, `02-system-drive-row.png`).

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

| # | Requirement | Cost | Decision |
|---|---|---|---|
| T22 | sticky keys for every modifier | latching Super would take away tapping Super for the lens | Shift, Ctrl and Alt latch; Super does not. Every Super shortcut is an action the lens runs by name |
| T23 | one unified look | qpdfview (Qt) gets STRATA's colours and fonts but Fusion's shapes; Evince (GTK 3) would be fully themed | qpdfview: same memory, 109 MB less on disk. The look differs in shapes, not colours |
| T24 | the modern web on 1 GB | Falkon's engine (Chromium via QtWebEngine) is current, but a few sites check for Firefox or Chrome by name | Falkon by default (37 % less memory than Firefox ESR, a seventh of its idle CPU); Firefox ESR is one click away |
| T25 | video without a GPU | `vo=wlshm` scales with swscale on the CPU (no GPU shaders, simpler scaling) | chosen only when there is no `/dev/dri/renderD*`: 59 MiB less than OpenGL on llvmpipe; machines with a GPU keep mpv's default |
| T26 | installable from a CD | the 0.6 ISO is 862 MiB, beyond a 700 MB CD | USB stick or DVD: machines of 2008 boot both; a CD-sized image would mean dropping the browser |
| T27 | Settings installs only what it lists | the program search can install any desktop application in Debian (and its dependencies) | allowed, after the administrator password: the verb checks the AppStream catalogue, so libraries, services and tools stay out of reach |
| T28 | the shell must always be there | restarting it hides crashes | restarted at most 3 times a minute, each logged; after a fourth crash the compositor's own shortcuts still work (Super+Return opens a terminal, where `strata-shell &` starts it again) |

## 9. Tests

| Test | Result |
|---|---|
| `tests/shell/headless-test.sh` | 35/35: icon cache rendered, icons in lens and toast, battery cap, close fade with the compositor surviving, slow keys drop short presses and accept held ones, five Shift taps, latched Alt + Tab switches windows, a killed shell restarted and the restart limit |
| `tests/settings/headless-test.sh` | all pass, including the `app-install` argument checks |
| `tests/qemu/apps-test.py` | measurement image at 1 GB and 2 GB (12 programs each), final 0.6 image at 1 GB: desktop up, drive toast and DRIVE row after a hot-plugged USB stick, the killed shell restarted by the compositor, every program mapped a window, no GTK theme errors, no OOM kills |
| `tests/compositor/headless-test.sh` | 18/18; the lock check now accepts strata-lock taking over a locker that died |

## 10. Known gaps and Phase 6 TODO list

| Item | Planned | Why not now |
|---|---|---|
| Screen magnifier (zoom) | known limitation | needs a scaled re-render of the scene around the pointer every frame; on pixman that is the most expensive operation STRATA could add, and it has to be measured on the Atom-class machines first |
| Accessibility tree (AT-SPI) for the Spine, lens and strata | see TESTING.md §5 | Orca reads programs but not the shell's own surfaces; AT-SPI adds the at-spi2 bus daemons to the session, so it will start only with the screen reader |
| Translations (Settings, installer, shell) | see TESTING.md §5 | the strings settle with this phase; gettext catalogues come next |
| VPN in Settings › Network | see TESTING.md §5 | ConnMan's VPN plugins need their own agent dialogs |
| Touchscreens, drawing tablets, pointer constraints, input methods | see TESTING.md §5 | carried over from Phase 3 |
| Inline images in notifications (`image-data` hint) | see TESTING.md §5 | the shell shows the sender's icon; raw image data would need a scaling path in the shell |
| Removing programs installed from the search | see TESTING.md §5 | search results show "installed"; programs from the curated list can be removed |
| Bluetooth row and night light on real hardware | see TESTING.md §5 | QEMU has no Bluetooth adapter and its virtual display no gamma ramps; both are built but have not run yet |
| Timings on real 2008 hardware | see TESTING.md §5 | the test host has no KVM: QEMU emulates the CPU, so start-up times here are several times too slow; memory figures are valid |
| foot and Qt programs re-theme on their next start | documented limitation | GTK 3 programs follow at once (§3) |
