# STRATA desktop: compositor and theme engine (Phase 3)

Phase 3 delivers `strata-wm` (the Wayland compositor), `strata-ctl` (its
command-line control), `libstrata` (shared configuration and theme code) and
`strata-themegen` (one set of theme tokens → GTK, Qt and terminal themes).
The shell drawn on top (Spine, lens, strata, notifications, lock screen,
login) is Phase 4: [SHELL.md](SHELL.md). `strata-wm --greeter` (the login
screen's compositor mode) is described there.

## 1. Components

| Program / package | Language | What it does |
|---|---|---|
| `strata-wm` (`strata-wm`) | C, wlroots 0.18 | compositor: levels, FILL/PAIR/float, ridge decorations, key bindings, Alt+Tab, layer shell, session lock, Xwayland, visual tiers |
| `strata-ctl` (`strata-wm`) | C, wayland-client | prints state, watches events, runs any action |
| `strata-session` (`strata-wm`) | sh | applies the theme, starts `strata-wm` with its log in the journal |
| `strata-themegen` (`strata-theme`) | C | renders theme templates into GTK 3, GTK 4/libadwaita, Qt 5/6 and foot configuration |
| `libstrata` (static) | C | INI parser, theme tokens + WCAG contrast check, `strata.conf`, XDG paths |
| `strata-fonts` | data | Lexend (OFL) + fontconfig rules (Lexend sans, JetBrains Mono mono) |

Source: `src/` (one Meson project at the repository root), data in `data/`
and `theme/`, protocol XML in `src/protocols/`.

### 1.1 strata-wm modules

| File | Responsibility |
|---|---|
| `main.c` | start-up, GPU-aware renderer choice, environment for clients, process spawning (one systemd scope per app), orderly shutdown |
| `output.c` | outputs, automatic scale (DPI rules of DESIGN.md §8), frame loop, wlr-output-management, gamma control |
| `layer.c` | layer-shell surfaces, exclusive zones, slide-in of `strata-*` panels, lens dim |
| `view.c` | windows: map/unmap, focus, geometry, open animation, xdg-shell, popups, decorations, foreign-toplevel |
| `xwayland.c` | X11 windows (managed and override-redirect), Xwayland started on first use |
| `layout.c` | levels, FILL/PAIR/float/fullscreen, level switching and pruning |
| `ridge.c` | the ridge decoration drawn with pixman + fcft |
| `input.c` | keyboards, pointer, Super-tap, ridge controls, move/resize grabs, drag and drop |
| `keys.c` | `keys.conf`, the action table, Alt+Tab switcher |
| `anim.c` | animation engine, visual tiers, start-up probe, runtime frame guard |
| `lock.c` | ext-session-lock: stays locked if the locker dies |
| `protocols.c` | presentation time, viewporter, fractional scale, screencopy, data control, idle, activation, … |
| `ipc.c` | `strata-shell-v1`, offered only to STRATA's own executables |

### 1.2 Renderer choice (ARCHITECTURE.md §4.3)

At start-up `strata-wm` inspects the DRM device: no render node, a KMS-only
driver (`gma500`, `simpledrm`, `bochs-drm`, …) or an Intel gen3 PCI id → the
**pixman** software renderer; otherwise GLES2, falling back to pixman if GLES2
cannot start. Override with `[display] renderer =` in `strata.conf` or the
`STRATA_RENDERER` environment variable. The log states the decision, e.g.
`renderer: pixman (bochs-drm has no render node (no 3D acceleration))`.

### 1.3 Visual tiers

The probe composites one full-output ARGB frame with pixman for 100 ms and
applies DESIGN.md §7: STILL below 1.2 GB RAM or above 12 ms/frame; LITE with
software rendering below 2.5 GB or above 6 ms; FULL otherwise. During
animations the compositor records frame intervals; two animations in a row
with more than 25 % late frames drop the session one tier. `strata-wm --probe
1366x768` runs the benchmark alone. The result is exported as
`STRATA_VISUAL_TIER` and written to `$XDG_RUNTIME_DIR/strata/visual.env`.

## 2. Configuration

| File | Purpose |
|---|---|
| `/usr/share/strata/defaults/strata.conf` | defaults (theme, accent, text scale, visual mode, renderer, scale, keyboard, pointer, apps, session) |
| `~/.config/strata/strata.conf` | only the keys the user changes |
| `/usr/share/strata/defaults/keys.conf` | all bindings of DESIGN.md §10 |
| `~/.config/strata/keys.conf` | user bindings; `Combo = none` removes a default |
| `/usr/share/strata/themes/*.theme` | theme tokens (Basalt, Basalt High Contrast, Chalk) |

`strata-ctl reload` (or `SIGHUP`) re-reads everything and re-colours the
desktop in place. `$STRATA_DATA_DIR` points all of this at another directory
(development and tests).

Keys.conf syntax: `Modifiers+Key = action [argument]`, modifiers `Super`,
`Alt`, `Ctrl`, `Shift`; `Super` alone is a tap of the Super key.

## 3. Actions (key bindings, `strata-ctl`, shell)

| Action | Argument | Effect |
|---|---|---|
| `level`, `send` | 1–9 | go to level / send focused window there |
| `level-up`, `level-down`, `carry-up`, `carry-down` | — | move between levels (with the window for carry-*) |
| `level-name` | text | name the current level |
| `fill`, `pair` | `left`/`right` | layouts |
| `swap`, `pair-resize` | ±fraction | PAIR halves |
| `float`, `fullscreen`, `close` | — | focused window |
| `switch` | `next`/`prev` | Alt+Tab switching (live raise; release Alt to keep) |
| `focus-prev`, `focus-app`, `focus` | id | focus changes |
| `spawn` | app key or command | `[apps]` entries (`terminal`, `files`, …) or a command |
| `exec` | command | run a command |
| `screenshot` | `screen`/`window`/none | `screen` and `window` save directly with grim; no argument opens the screenshot rows in the lens |
| `visual-mode` | `auto`/`full`/`lite`/`still`/`cycle` | visual tier |
| `reduce-motion`, `lock`, `vt` n, `reload`, `quit` | | |
| `lens`, `context`, `system`, `notifications`, `dnd`, `help`, `clipboard`, `command`, `session-menu`, `task-monitor`, `display-mode`, `text-size`, `screen-reader`, `high-contrast`, `clear-notifications` | | forwarded to `strata-shell` ([SHELL.md](SHELL.md)) |
| `volume`, `brightness` | `up`/`down`/`mute` | through the shell (Spine OSD); without the shell, `wpctl` / `brightnessctl` directly |

```bash
strata-ctl state
```

```bash
strata-ctl pair left
```

## 4. Theme engine

`strata-themegen apply` renders `/usr/share/strata/theme-templates/*.in` as
listed in their `manifest`:

| Output | Destination | Mode |
|---|---|---|
| GTK 3 colours + widget shapes | `~/.config/gtk-3.0/strata.css` (+ `gtk.css` import, `settings.ini`) | replace (+ managed) |
| GTK 4 / libadwaita colours | `~/.config/gtk-4.0/strata.css` (+ `gtk.css` import) | replace (+ managed) |
| Qt palette | `~/.config/qt5ct/colors/strata.conf`, `~/.config/qt6ct/colors/strata.conf` (+ `qt5ct.conf`, `qt6ct.conf`) | replace (+ managed) |
| foot font and colours | `~/.config/foot/strata-colors.ini` (+ `foot.ini` include) | replace (+ managed) |
| tokens for scripts | `~/.local/state/strata/theme.env` | replace |

* **replace**: STRATA's own file, rewritten when its content changes.
* **managed**: written only while missing or still carrying the generated
  marker; a file the user wrote is never overwritten.
* Files are written only when the content changes: a second `apply` writes nothing.
* `strata-themegen check` verifies every theme × accent combination for
  ≥ 4.5:1 contrast; `apply` refuses an unreadable combination unless `--force`.

Template syntax: `{{ path | filter args | … }}` with paths `color.ROLE`,
`accent.NAME`, `accent`, `theme.*`, `font.*` (scaled by `text-scale`),
`shape.*`, `motion.*`, `motion.toolkit`, `path.config|state|home`, `marker`,
and filters `hex`, `hexa`, `nohash`, `rgb`, `argb`, `alpha A`, `mix COLOR T`,
`int`, `pt`, `scale F`, `bool10`. Unknown tokens or filters fail with
`file:line`.

## 5. Tests

| Test | Where | What it checks |
|---|---|---|
| `tests/compositor/headless-test.sh` | Debian 13 builder, headless backend, pixman, 1366×768 | 19 checks: output management, FILL, PAIR, float, levels and tags, Xwayland, level pruning, theme reload, tier pinning, own memory < 24 MB, idle CPU < 1 %, session lock survives a killed locker, clean exit; screenshots in `tests/out/phase3/` |
| `tests/qemu/boot-test.py --desktop` | QEMU, no KVM, `-vga std` | the live ISO boots, greetd's autologin starts the desktop through DRM/KMS (Phase 3: a tty1 autostart), `strata-ctl` opens a terminal, memory is measured, the VGA screen is captured |

```bash
sudo build/builder/builder.sh run /src/tests/compositor/headless-test.sh
```

```bash
tests/qemu/boot-test.py build/out/strata-0.3-amd64-standard.iso --mem 1024 --desktop
```

## 6. Phase 3 results (2026-12-08)

| Measurement | Result |
|---|---|
| Compiler warnings (warning level 2, `-Wformat=2`) | 0 |
| Headless test | 19/19 passed |
| `strata-wm` own memory (anonymous), 4 windows | 2.8 MiB (RSS 31 MiB includes 11 MiB of clients' window buffers it maps and 5 MiB of shared libraries) |
| `strata-wm` idle CPU over 10 s | 0.00 % |
| Live ISO, 1 GB, BIOS: memory in use at text login / with compositor + terminal | 106.6 MiB / **121.9 MiB** |
| Live ISO, 2 GB, UEFI: same | 129.2 MiB / **145.4 MiB** |
| Renderer chosen in QEMU (`bochs-drm`) | pixman, reason logged |
| Visual tier in QEMU | STILL (967 MB / 1967 MB RAM, 34–38 ms per emulated frame) |
| ISO size | 602 MiB (standard) |

Screen of the live ISO in QEMU (1 GB, BIOS, no GPU acceleration):
`tests/out/desktop/*.desktop.png` (not committed; produced by the test).

## 7. Known gaps and Phase 3 TODO list

Status after Phase 4: the first four rows are done (see [SHELL.md](SHELL.md));
the close animation moved to Phase 6.

| Item | Planned |
|---|---|
| Shell-side actions (lens, strata, notifications, help, session menu, screenshot UI) are forwarded over `strata-shell-v1` but nothing answers yet; without the shell there is no Spine, so windows use the full width | **done in Phase 4** |
| `strata-lock` and the greeter do not exist yet; the `lock` action starts `strata-lock`. Locking itself is implemented and tested with `swaylock` | **done in Phase 4** |
| The live session starts the desktop from `/etc/profile.d` on tty1 (boot entry "text console only" skips it) until greetd + `strata-greet` arrive | **done in Phase 4** (greetd) |
| Window close animation (needs a snapshot of the last frame) | **done in Phase 6** (FULL tier; [APPS.md](APPS.md) §5) |
| Magnifier zoom, sticky keys, slow keys | sticky and slow keys **done in Phase 6**; magnifier: known limitation ([TESTING.md](TESTING.md) §5.2) |
| Touchscreens, drawing tablets, pointer constraints (games), input methods (text-input/input-method) | known limitation ([TESTING.md](TESTING.md) §5.2) |
| Display settings made with `wlr-randr` are not saved | **done in Phase 5**: Settings › Display writes `[output:NAME]` ([SETTINGS.md](SETTINGS.md) §5) |
| GTK 3 theme covers colours and key widgets only; libadwaita takes colours only | **done in Phase 6**: complete GTK 3 theme; libadwaita stays colours-only by design (T4) |
| foot and Qt programs pick up a new theme when they next start | documented limitation; GTK 3 programs now follow at once ([APPS.md](APPS.md) §3) |
| Multi-monitor: implemented (levels per output, swap on `level`), tested with one output only | **tested in Phase 7** (`tests/compositor/multihead-test.sh`, 14 checks) |
| i686 desktop build not built yet | not done: known limitation ([TESTING.md](TESTING.md) §5.2) |
