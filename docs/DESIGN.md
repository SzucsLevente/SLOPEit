# STRATA — Interface Design: "Cross-Section"

Status: Phase 1 deliverable. Everything here is a specification that Phases 3–6 implement.
Measurements are given at scale 1.0 (96 dpi); they scale with the output scale factor.

---

## 1. Concept

**Name:** Cross-Section.

**One-sentence idea:** The screen is a geological cross-section of fixed layers, each with one
meaning — the work you are doing, the things related to it, and the machine underneath — and a
single lens that drills straight through all of them.

### 1.1 The five spatial rules (invariants the code must enforce)

1. **One home per thing.** Every element has exactly one place where it lives and one place where
   it comes from. If it moves, it moves out of its home and back into it.
2. **The left edge is the Spine.** Its top half is *navigation* (lens, context, levels); its
   bottom half is *the machine* (network, sound, battery, notifications, time). Nothing else
   lives on the edges. The right edge stays free, so app scrollbars keep the "throw the mouse to
   the edge" advantage.
3. **The middle is the Focus stratum.** It shows one app, or a pair. Windows never open at
   random positions: a new window opens in the Focus stratum of the current level, a dialog
   opens centred on its parent, and nothing on another level can steal focus.
4. **The lens is always at the same place** (top-centre of the active Focus stratum, same width).
   It is the one way to do anything by keyboard, and every lens item can also be clicked.
5. **Quiet by default.** The Spine shows dim readouts. Colour appears only for meaning: accent =
   "you are here / selected", amber = "needs attention soon", red = "needs attention now".

### 1.2 Why it is learnable in 5 minutes

The first-run card teaches exactly three things, and every other feature is a consequence of them:

1. **Press Super (◆) and type what you want** — apps, files, windows, settings, math.
2. **The left edge is everything else:** your windows at the top, the machine at the bottom.
   Click it or press Alt+Tab.
3. **Levels are floors.** Put different tasks on different levels: Super+Page Up / Page Down.

### 1.3 Why it does not look like an existing desktop

| Existing desktops have | Cross-Section has instead |
|---|---|
| taskbar / dock with app icons | no app icons on screen; a 36 px Spine of monospace readouts |
| start menu / app grid / launcher overlay | the lens: a search line that shows an index only when empty |
| overlapping free-floating windows | FILL or PAIR per level; floating only for dialogs and opt-in |
| workspaces as a strip or grid | levels as depth: you go *down* and *up*, the gauge shows depth |
| blur, glass, rounded corners, soft shadows | flat fills, 1 px lines, 45° chamfered corners, solid "shelf" bands |
| title bars with centred titles | a 24 px *ridge* with a `level·position` tag, left-aligned title |

---

## 2. Anatomy

| Part | Home | Size (1×) | Meaning |
|---|---|---|---|
| **Spine** | left edge, full height | 36 px wide (30 px compact) | navigation (top) + machine (bottom) |
| **Focus stratum** | everything right of the Spine | rest of screen | the app(s) you are using |
| **Ridge** | top of each window | 24 px high | window tag, title, controls (split, fill/float, close) |
| **Context stratum** | grows out of the Spine's `◧` readout | 300 px wide (26 %, 280–380) | windows of this level, levels, related files, clipboard |
| **System stratum** | grows out of the Spine's bottom readouts | 380 px wide, anchored bottom | toggles, sliders, notifications, battery, date, power |
| **Lens** | top-centre of the Focus stratum | 56 % width, 480–760 px | search/launch/command/math/switch |
| **Toasts** | out of the Spine's `●` readout | 360 px wide | notifications, max 3 stacked upward |
| **OSD** | inside the Spine readout it belongs to | — | volume/brightness: the readout itself fills as a bar |

Spine, top to bottom:

```
 ◎      lens button (click = open lens)
 ◧3     context button + window count on this level
 ·1     level gauge: one row per level, ▸ = current, accent colour
 ▸2     click = go to level, scroll = move between levels,
 ·3     drag a window's ridge onto a number = move it there
 +      new empty level (levels below the last one are created automatically)
 ...    (empty flexible space — no meaning, never used)
 ≋      network readout (bars; amber = limited; red = offline)
 ◁)     sound readout (scroll = volume, middle-click = mute)
 82     battery % (hidden on desktops; amber ≤ 20 %, red ≤ 8 %)
 ●2     notification count (hidden when 0)
 14     time, hours
 32     time, minutes (click any readout = System stratum at that section)
```

---

## 3. Mockups

All mockups show a 1366×768 screen at 1× (one character ≈ 15×27 px). `▌` marks the current
selection (a 3 px accent bar), `━` the focused window's accent line, `╱` the 45° chamfer.

### 3.1 Main screen — FILL layout (one app)

```
┌────┬─────────────────────────────────────────────────────────────────────────────────────┐
│ ◎  │ 2·1  Text Editor — notes.txt                                               ◫  ▢  ✕  │
│────│━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━│
│ ◧3 │                                                                                     │
│────│                                                                                     │
│ ·1 │                                                                                     │
│ ▸2 │                                                                                     │
│ ·3 │                                                                                     │
│ +  │                                                                                     │
│    │                                                                                     │
│    │                                                                                     │
│    │                              F O C U S   S T R A T U M                              │
│    │                                                                                     │
│    │                 one app, edge to edge — the thing you are doing now                 │
│    │                                                                                     │
│    │                       (no desktop icons, no taskbar, no dock)                       │
│    │                                                                                     │
│    │                                                                                     │
│    │                                                                                     │
│────│                                                                                     │
│ ≋  │                                                                                     │
│ ◁) │                                                                                     │
│ 82 │                                                                                     │
│ ●2 │                                                                                     │
│────│                                                                                     │
│ 14 │                                                                                     │
│ 32 │                                                                                     │
└────┴─────────────────────────────────────────────────────────────────────────────────────┘
```

### 3.2 Main screen — PAIR layout (two apps side by side)

```
┌────┬──────────────────────────────────────────┬──────────────────────────────────────────┐
│ ◎  │ 2·1  Terminal — ~/src           ◫  ▢  ✕  │ 2·2  Text Editor — main.c       ◫  ▢  ✕  │
│────│━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━┃──────────────────────────────────────────│
│ ◧3 │                                          │                                          │
│────│                                          │                                          │
│ ·1 │                                          │                                          │
│ ▸2 │                                          │                                          │
│ ·3 │                                          │                                          │
│ +  │                                          │                                          │
│    │                                          │                                          │
│    │                                          │                                          │
│    │                                          │                                          │
│    │               focused half               │               second half                │
│    │        (accent line under ridge)         │       (drag the divider to resize)       │
│    │                                          │                                          │
│    │                                          │                                          │
│    │                                          │                                          │
│    │                                          │                                          │
│    │                                          │                                          │
│────│                                          │                                          │
│ ≋  │                                          │                                          │
│ ◁) │                                          │                                          │
│ 82 │                                          │                                          │
│ ●2 │                                          │                                          │
│────│                                          │                                          │
│ 14 │                                          │                                          │
│ 32 │                                          │                                          │
└────┴──────────────────────────────────────────┴──────────────────────────────────────────┘
```

PAIR is per level: Super+Left / Super+Right puts the focused window into that half and the
previously used window into the other one. On a 1024×600 netbook each half is ~494 px, which is
enough for a terminal + editor; the divider stops at 360 px minimum per side.

### 3.3 Command lens — typing (mixed results)

```
┌────┬─────────────────────────────────────────────────────────────────────────────────────┐
│ ◎  │ 2·1  Text Editor — notes.txt                                               ◫  ▢  ✕  │
│────│━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━│
│ ◧3 │                                                                                     │
│────│          ╱─────────────────────────────────────────────────────────────────┐        │
│ ·1 │         │ ◎  fire▌                                                  ALL  ⇥ │        │
│ ▸2 │         ├──────────────────────────────────────────────────────────────────┤        │
│ ·3 │         │▌APP   Firefox ESR                 web browser             ⏎ open │        │
│ +  │         │ APP   Firewall Config             system tool                    │        │
│    │         │ WIN   Firefox — Bug 1832          level 1 · 2nd             ⏎ go │        │
│    │         │ FILE  fire-safety.pdf             ~/Documents · 2 d       ⏎ open │        │
│    │         │ SET   Firewall                    Settings › Network             │        │
│    │         │ WEB   Search the web for “fire”                                  │        │
│    │         │                                                                  │        │
│    │         ├──────────────────────────────────────────────────────────────────┤        │
│    │         │ ↑↓ select   ⏎ run   ⇧⏎ alt action   → more   ⇥ scope             │        │
│    │         │ = math   > command   / files   @ windows   # settings   ? help   │        │
│    │         └──────────────────────────────────────────────────────────────────┘        │
│    │                                                                                     │
│────│                                                                                     │
│ ≋  │                                                                                     │
│ ◁) │                                                                                     │
│ 82 │                                                                                     │
│ ●2 │                                                                                     │
│────│                                                                                     │
│ 14 │            focus stratum stays visible under a flat 55 % shade (no blur)            │
│ 32 │                                                                                     │
└────┴─────────────────────────────────────────────────────────────────────────────────────┘
```

### 3.4 Command lens — empty (the index; replaces a start menu for mouse users)

```
┌────┬─────────────────────────────────────────────────────────────────────────────────────┐
│ ◎  │ 2·1  Text Editor — notes.txt                                               ◫  ▢  ✕  │
│────│━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━│
│ ◧3 │                                                                                     │
│────│          ╱─────────────────────────────────────────────────────────────────┐        │
│ ·1 │         │ ◎  ▌type: app, file, window, setting, 2+2 …               ALL  ⇥ │        │
│ ▸2 │         ├──────────────────────────────────────────────────────────────────┤        │
│ ·3 │         │ PINNED    ▌Files   Terminal   Browser   Editor   Settings        │        │
│ +  │         │                                                                  │        │
│    │         │ RECENT     notes.txt · budget.ods · ~/Downloads · IMG_0412.jpg   │        │
│    │         │                                                                  │        │
│    │         │ ALL APPS   Accessories   Graphics   Internet   Office            │        │
│    │         │            Sound & Video   System   Games                        │        │
│    │         │                                                                  │        │
│    │         │ WINDOWS    3 on this level · 2 on level 1                        │        │
│    │         │                                                                  │        │
│    │         │ SYSTEM     Settings · Lock · Log out · Restart · Shut down       │        │
│    │         ├──────────────────────────────────────────────────────────────────┤        │
│    │         │ mouse: click any item · keyboard: arrows + ⏎ · just start typing │        │
│────│         └──────────────────────────────────────────────────────────────────┘        │
│ ≋  │                                                                                     │
│ ◁) │                                                                                     │
│ 82 │                                                                                     │
│ ●2 │                                                                                     │
│────│                                                                                     │
│ 14 │            focus stratum stays visible under a flat 55 % shade (no blur)            │
│ 32 │                                                                                     │
└────┴─────────────────────────────────────────────────────────────────────────────────────┘
```

### 3.5 Command lens — math and units

```
┌────┬─────────────────────────────────────────────────────────────────────────────────────┐
│ ◎  │ 2·1  Text Editor — notes.txt                                               ◫  ▢  ✕  │
│────│━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━│
│ ◧3 │                                                                                     │
│────│          ╱─────────────────────────────────────────────────────────────────┐        │
│ ·1 │         │ ◎  = 1366*768*4 B in MiB▌                                CALC  ⇥ │        │
│ ▸2 │         ├──────────────────────────────────────────────────────────────────┤        │
│ ·3 │         │▌ =    4.001953125 MiB                                     ⏎ copy │        │
│ +  │         │  ≈    4.0 MiB  ·  4 196 352 B  ·  4.20 MB                        │        │
│    │         │                                                                  │        │
│    │         │  also works: 12 km in mi · 0x1F to dec · 30 % of 1850            │        │
│    │         ├──────────────────────────────────────────────────────────────────┤        │
│    │         │ the result updates as you type · ⏎ copies it · Ctrl+C too        │        │
│    │         └──────────────────────────────────────────────────────────────────┘        │
│    │                                                                                     │
│    │                                                                                     │
│    │                                                                                     │
│    │                                                                                     │
│    │                                                                                     │
│────│                                                                                     │
│ ≋  │                                                                                     │
│ ◁) │                                                                                     │
│ 82 │                                                                                     │
│ ●2 │                                                                                     │
│────│                                                                                     │
│ 14 │            focus stratum stays visible under a flat 55 % shade (no blur)            │
│ 32 │                                                                                     │
└────┴─────────────────────────────────────────────────────────────────────────────────────┘
```

Lens behaviour:

* Results are typed rows: `APP`, `WIN`, `FILE`, `DIR`, `SET` (settings page), `CMD`, `=` (math),
  `CLIP`, `PROC`, `WEB`. The type tag is always in the same column, so the eye learns it once.
* Ranking = text match quality × frecency (stored in `~/.local/state/strata/lens.frecency`,
  flushed at most once per minute to save disk writes).
* **Scopes** (Tab cycles, or type a prefix): ALL · APPS · WINDOWS (`@`) · FILES (`/` or `~`) ·
  SETTINGS (`#`) · COMMAND (`>`, runs a shell command; Shift+Enter runs it in a terminal) ·
  CALC (`=`) · CLIPBOARD (Super+V) · HELP (`?`).
* **→** on a result opens its action list (app: new window / open on level n; file: open with… /
  show in folder / copy path; window: go / close / move to level n; process: stop / kill).
* The WEB row is last, never auto-selected, and only appears when online.
* File search uses the recent-files list and a `plocate` database. There is no content indexer
  (see ARCHITECTURE §13, trade-off T9).

### 3.6 Window switching — Alt+Tab (the Context stratum in switch mode)

```
┌────┬─────────────────────────────────────────────────────────────────────────────────────┐
│ ◎  │ 2·1  Terminal — ~/src                                                      ◫  ▢  ✕  │
│────│━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━│
│ ◧3 ◂ ╱────────────────────────────────┐                                                  │
│────││ WINDOWS · LEVEL 2 “work”        │                                                  │
│ ·1 ││                                 │                                                  │
│ ▸2 ││  Text Editor          notes.txt │                                                  │
│ ·3 ││▌ Terminal                 ~/src │                                                  │
│ +  ││  Files                Documents │                                                  │
│    ││                                 │                                                  │
│    │├─────────────────────────────────┤                                                  │
│    ││ LEVELS                          │                                                  │
│    ││  1  web               2 windows │         the highlighted window is raised         │
│    ││▸ 2  work              3 windows │         live as a preview — no thumbnails        │
│    ││  3  —                     empty │              release Alt to keep it              │
│    ││                                 │                                                  │
│    │├─────────────────────────────────┤                                                  │
│    ││ RELATED · Terminal              │                                                  │
│    ││  ~/src/strata               now │                                                  │
│────││  ~/src/build.log          5 min │                                                  │
│ ≋  ││  ~/.config/foot             Mon │                                                  │
│ ◁) ││                                 │                                                  │
│ 82 ││ CLIPBOARD  “sudo apt upgrade”   │                                                  │
│ ●2 ││                                 │                                                  │
│────│├─────────────────────────────────┤                                                  │
│ 14 ││ hold Alt · Tab next · ⇧Tab back │                                                  │
│ 32 │└─────────────────────────────────┘                                                  │
└────┴─────────────────────────────────────────────────────────────────────────────────────┘
```

* Alt+Tab opens the Context stratum out of its `◧` home; the list is most-recently-used,
  current level first, then other levels grouped under their level name.
* The highlighted window is raised in the Focus stratum as a live preview. No thumbnails are
  rendered, which costs nothing on software rendering.
* Super+C opens the same panel without switch mode (it stays open; arrows + Enter, Del closes a
  window, F2 renames a level, Shift+1…9 sends the selected window to that level).

### 3.7 System stratum (Super+S, or click any bottom readout)

```
┌────┬─────────────────────────────────────────────────────────────────────────────────────┐
│ ◎  │ 2·1  Text Editor — notes.txt                                               ◫  ▢  ✕  │
│────│━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━│
│ ◧3 │                                                                                     │
│────│                                                                                     │
│ ·1 │                                                                                     │
│ ▸2 │                                                                                     │
│ ·3 │                                                                                     │
│ +  │ ╱──────────────────────────────────────────────┐                                    │
│    ││ SYSTEM                          Super+S · esc │                                    │
│    │├───────────────────────────────────────────────┤                                    │
│    ││ NETWORK        HomeNet  ▂▄▆█           [ ON ] │                                    │
│    ││ BLUETOOTH      no devices              [ OFF] │                                    │
│    ││ SOUND          ━━━━━━━━━━━──── 70 %        ◁) │                                    │
│    ││ BRIGHTNESS     ━━━━━━━──────── 45 %         ☼ │                                    │
│    ││ DO NOT DISTURB                         [ OFF] │                                    │
│    ││ VISUAL MODE    LITE  (auto-detected)        ▸ │                                    │
│    │├───────────────────────────────────────────────┤                                    │
│    ││ NOTIFICATIONS (2)                   clear all │                                    │
│────││▌Updates    4 security updates           10:02 │                                    │
│▌≋  ◂│ USB        KINGSTON mounted             13:58 │                                    │
│ ◁) │├───────────────────────────────────────────────┤                                    │
│ 82 ││ BATTERY  82 % · 3 h 10 min left               │                                    │
│ ●2 ││ MON 7 DECEMBER 2026 · week 50                 │                                    │
│────│├───────────────────────────────────────────────┤                                    │
│ 14 ││ lock   sleep   log out   restart   shut down  │                                    │
│ 32 │└───────────────────────────────────────────────┘                                    │
└────┴─────────────────────────────────────────────────────────────────────────────────────┘
```

### 3.8 Notification toast

```
│────│
│ ≋  │  ╱─────────────────────────────────────────┐
│ ◁) │ │ USB DRIVE                            now │
│ 82 │ │ KINGSTON (14.9 GB) is ready              │  slides out of the ● readout, stays 5 s,
│▌●3 │◂│                                          │  then folds back into the counter: ●3
│────│ │ [ Open ]   [ Eject ]                   ✕ │
│ 14 │ └──────────────────────────────────────────┘
│ 32 │
└────┴─────────────────────────────────────────────
```

Notifications are never shown in the middle of the screen. Critical ones (battery ≤ 5 %,
disk full) stay until dismissed and turn the readout red.

### 3.9 Settings — network page

```
┌────┬─────────────────────────────────────────────────────────────────────────────────────┐
│ ◎  │ 2·3  Settings                                                              ◫  ▢  ✕  │
│────│━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━│
│ ◧3 │  ◎  search settings…                                             Super+,  ·  Ctrl+F │
│────├───────────────────────┬─────────────────────────────────────────────────────────────┤
│ ·1 │                       │                                                             │
│ ▸2 │ ▌01 NETWORK           │ NETWORK › WI-FI                                             │
│ ·3 │  02 BLUETOOTH         │                                                             │
│ +  │  03 DISPLAY           │ Wi-Fi                                              [■ ON ]  │
│    │  04 SOUND             │ ──────────────────────────────────────────────────────────  │
│    │  05 APPEARANCE        │▌HomeNet               ▂▄▆█   WPA2                connected  │
│    │  06 PERFORMANCE       │ Cafe_Free             ▂▄▆    open                           │
│    │  07 KEYBOARD & MOUSE  │ NETGEAR-24            ▂▄     WPA2                           │
│    │  08 ACCESSIBILITY     │ (hidden network…)                                           │
│    │  09 POWER             │                                                             │
│    │  10 PRINTERS          │ Airplane mode                                      [□ OFF]  │
│    │  11 USERS             │                                                             │
│    │  12 UPDATES           │ WIRED                                                       │
│    │  13 SOFTWARE          │ ──────────────────────────────────────────────────────────  │
│────│  14 DATE & TIME       │ enp2s0                                     cable unplugged  │
│ ≋  │  15 ABOUT             │                                                             │
│ ◁) │                       │ VPN                                                         │
│ 82 │                       │ ──────────────────────────────────────────────────────────  │
│ ●2 │                       │ + add VPN (WireGuard / OpenVPN)                             │
│────│                       │                                                             │
│ 14 │                       │                                                             │
│ 32 │                       │                                                             │
└────┴───────────────────────┴─────────────────────────────────────────────────────────────┘
```

### 3.10 Settings — performance page (low-end mode lives here)

```
┌────┬─────────────────────────────────────────────────────────────────────────────────────┐
│ ◎  │ 2·3  Settings                                                              ◫  ▢  ✕  │
│────│━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━│
│ ◧3 │  ◎  search settings…                                             Super+,  ·  Ctrl+F │
│────├───────────────────────┬─────────────────────────────────────────────────────────────┤
│ ·1 │                       │                                                             │
│ ▸2 │  01 NETWORK           │ PERFORMANCE                                                 │
│ ·3 │  02 BLUETOOTH         │                                                             │
│ +  │  03 DISPLAY           │ Visual mode       ▌AUTO   FULL   LITE   STILL               │
│    │  04 SOUND             │   detected:  LITE — software rendering (pixman),            │
│    │  05 APPEARANCE        │               2 GB RAM, Core 2 Duo, 7.8 ms/frame            │
│    │ ▌06 PERFORMANCE       │ ──────────────────────────────────────────────────────────  │
│    │  07 KEYBOARD & MOUSE  │ Animations                                   short (90 ms)  │
│    │  08 ACCESSIBILITY     │ Depth shading                                          off  │
│    │  09 POWER             │ Window previews in context                             off  │
│    │  10 PRINTERS          │ ──────────────────────────────────────────────────────────  │
│    │  11 USERS             │ Compressed RAM (zram)                 1.0 GB · zstd · 2.9×  │
│    │  12 UPDATES           │ Boot file prefetch (HDD)                           [■ ON ]  │
│    │  13 SOFTWARE          │ Keep logs on disk                                  [□ OFF]  │
│────│  14 DATE & TIME       │ CPU security mitigations                           [■ ON ]  │
│ ≋  │  15 ABOUT             │   turning this off is faster on 2008-era CPUs               │
│ ◁) │                       │   but unsafe — needs restart, asks for password             │
│ 82 │                       │ ──────────────────────────────────────────────────────────  │
│ ●2 │                       │ Last boot: 13.4 s   Idle RAM: 171 MB   CPU: 0.3 %           │
│────│                       │                                                             │
│ 14 │                       │                                                             │
│ 32 │                       │                                                             │
└────┴───────────────────────┴─────────────────────────────────────────────────────────────┘
```

Settings rules: categories are numbered, and typing the number jumps there (`0` `6` → Performance).
The search field at the top is the lens scoped to `#`. Every page has the same structure:
section label in mono caps, a 1 px line, then rows of `label ............ value/control`, with
controls always right-aligned.

### 3.11 Lock screen

```
┌──────────────────────────────────────────────────────────────────────────────────────────┐
│                                                                                          │
│                                                                                          │
│                                                                                          │
│                                        1 4 : 3 2                                         │
│                                                                                          │
│                                   MONDAY · 7 DECEMBER                                    │
│                                                                                          │
│                                                                                          │
│                          ╱─────────────────────────────────────┐                         │
│                         │ ◎  ••••••••▌                       ⏎ │                         │
│                         └──────────────────────────────────────┘                         │
│                                                                                          │
│                          alex  ·  caps lock off  ·  layout: us                           │
│                                                                                          │
│                                                                                          │
│                                                                                          │
│ ≋ HomeNet   82 %                                             sleep   restart   shut down │
│                                                                                          │
└──────────────────────────────────────────────────────────────────────────────────────────┘
```

The password field is the same component as the lens input, so it looks familiar. The lock screen
is a separate process (`strata-lock`, ext-session-lock-v1). If it crashes, the compositor keeps the
screen locked and black, and restarts it.

---

## 4. Window model

* **Levels** are global and ordered 1…n. Level n+1 is created automatically when you move below
  the last non-empty level. Empty levels other than the last are removed when you leave them.
  Levels can be named (F2 in the Context stratum); unnamed levels show only their number.
* Each level has an MRU **stack** of windows and a **layout**: FILL (the top window fills the
  Focus stratum) or PAIR (the top two side by side, adjustable ratio).
* **Floating** is for: dialogs (always centred on their parent), windows with a fixed size hint,
  and windows the user toggles with Super+Down. Floating windows stay above the tiled layer of
  their level. A window floated out of the tiled layout becomes a card of 60 % × 70 % of the
  Focus stratum, centred, so it visibly floats instead of covering everything.
* **Fullscreen** hides the Spine. Pressing Super brings the lens up over it.
* **Focus never jumps between levels by itself.** A window that wants attention on another level
  makes that level's gauge row pulse once in amber and stay amber.
* **Multi-monitor:** levels are global; each output shows one level. The Spine is shown only on
  the primary output (one home); the lens opens on the output that has keyboard focus.
* **Ridge controls (right end, always in this order):** `◫` split into PAIR · `▢` FILL/float
  toggle · `✕` close. The `2·1` tag (level · position) is clickable and opens the Context stratum.
  Apps that draw their own title bar (GTK headerbars) are asked for server-side decorations via
  xdg-decoration. If an app insists on its own, the ridge shrinks to a 4 px tag strip so it is
  still identifiable.

---

## 5. Visual language

### 5.1 Colour tokens — "Basalt" (dark, default)

| Token | Hex | Use |
|---|---|---|
| `void` | `#07090C` | Spine background, lock screen, shelf bands |
| `base` | `#0D1117` | window background of STRATA apps |
| `raise` | `#141A22` | panels (context, system, lens) |
| `ridge` | `#1B232D` | ridges, inputs, selected row background |
| `line` | `#2B3642` | all 1 px lines and separators |
| `text` | `#E6EDF3` | primary text — 15.9:1 on `base` |
| `muted` | `#8B98A5` | secondary text, idle readouts — 6.0:1 on `raise` |
| `faint` | `#5C6773` | disabled only (WCAG exempt), never for information |
| `ok` | `#5BD68A` | success state |
| `warn` | `#F5C04A` | needs attention soon |
| `crit` | `#FF5C5C` | needs attention now |

**Accents** (the user picks one; each is ≥ 6:1 on `raise`, so text in accent stays readable):

| Name | Hex | | Name | Hex |
|---|---|---|---|---|
| Signal (default) | `#2FD5C8` | | Moss | `#8BD450` |
| Ember | `#F5A524` | | Flare | `#FF6B57` |
| Ion | `#9D8CFF` | | | |

Selected items are never shown as text on an accent-filled background. Selection is a 3 px accent
bar + `ridge` background, so contrast does not depend on the accent the user picked.

**Variants:** *Basalt High Contrast* (`#000000` / `#FFFFFF`, 2 px lines, accent `#FFD400`) and
*Chalk* (light: `#F4F6F8` base, `#11161C` text). Both are generated from the same token file.

### 5.2 Type

| Role | Font | Size (1×) | Notes |
|---|---|---|---|
| UI text | **Lexend** (OFL-1.1) | 13 px | geometric sans designed and tested for reading ease |
| Labels, tags, readouts | **JetBrains Mono** (OFL-1.1) | 11 px, CAPS, +6 % tracking | the "instrument" voice |
| Lens input | Lexend | 18 px | |
| Lock clock | JetBrains Mono | 64 px | |
| Terminal / editor | JetBrains Mono | 13 px | |
| Fallback (scripts outside Latin/Greek/Cyrillic) | DejaVu Sans / Noto (installable) | | |

Rendering: grayscale anti-aliasing with `hintslight`. Subpixel AA is off because the shell
composites text onto translucent-free flat colours and many old panels are BGR or 6-bit TN.

### 5.3 Shape and depth (no GPU effects)

* **Grid:** 4 px. Spine 36, ridge 24, row height 24 (28 at "comfortable" density), panel padding 12.
* **Corners:** square, except a **45° chamfer of 8 px on the top-left corner** of every floating
  surface (lens, panels, toasts, dialogs). It is drawn as one polygon fill in pixman and is the
  signature shape.
* **Lines:** 1 px `line`. The focused window gets a 2 px accent line under its ridge.
* **Flat depth ("shelf"):** a floating surface casts a solid 4 px `void` band on its right and
  bottom edges, offset by 4 px. It is a plain rectangle fill: no blur, no gradient, no alpha.
* **Dimming:** when the lens is open, the Focus stratum gets one solid fill of `void` at 55 %
  alpha. This is a single pixman OVER fill, and in the STILL tier it is skipped.
* **Icons:** shell glyphs (`◎ ◧ ≋ ◁) ● ◫ ▢ ✕`) are drawn as 1.5 px vector strokes, not taken from
  a font, so they stay crisp at every scale. App icons appear only in lens rows (16 px).

---

## 6. Motion

Motion explains *where something comes from and goes to*. Nothing moves for decoration.

| Event | Duration | What moves | Easing |
|---|---|---|---|
| Lens open | 120 ms | input line widens from centre, then rows drop down from it | decelerate |
| Lens close | 90 ms | reverse | accelerate |
| Context stratum in/out | 150 / 120 ms | slides right out of the Spine, from the `◧` row | decel / accel |
| System stratum in/out | 150 / 120 ms | slides right out of the Spine, anchored at the bottom | decel / accel |
| Toast in | 150 ms | slides right out of the `●` readout | decelerate |
| Toast out | 120 ms | slides back and the counter increments | accelerate |
| Level change | 180 ms | whole Focus stratum translates vertically (down = content moves up) | standard |
| Window open | 120 ms | clip-reveal downward from the ridge line | decelerate |
| Window close | 90 ms | clip-collapse upward into the ridge line | accelerate |
| FILL ↔ PAIR | 150 ms | clip edges move to the new geometry | standard |
| OSD (volume, brightness) | 0 ms | the readout fills instantly, no animation | — |

Easing curves: decelerate `cubic-bezier(0.2, 0.8, 0.2, 1)`, accelerate `(0.4, 0, 1, 1)`,
standard `(0.3, 0, 0.2, 1)`.

**Software-rendering rule:** animations only **translate** or **clip** existing buffers. They
never scale or fade window contents, because scaling and per-pixel alpha force CPU resampling of
every pixel each frame, while translate and clip are memcpy-class operations that damage tracking
keeps small.

---

## 7. Low-end mode (visual tiers)

| Tier | Animations | Shelf bands, dim overlay | Window preview on Alt+Tab | GTK/Qt app animations |
|---|---|---|---|---|
| **FULL** | as in §6 | on | live raise | on |
| **LITE** | durations × 0.6, max 90 ms; level change = 8 px nudge + cut | off | live raise | off |
| **STILL** | none (instant) | off | list only | off |

**Detection** (`strata-probe`, run at session start, takes < 150 ms):

1. `mem` = MemTotal; `renderer` = what the compositor got (gles2 or pixman); GPU PCI id.
2. A 100 ms micro-benchmark: composite a full-output-size ARGB rectangle with pixman OVER, which
   is exactly the per-frame worst case of our animations, giving `t_frame` in ms.
3. Tier = STILL if `mem < 1.2 GiB` or `t_frame > 12 ms`; else LITE if `renderer = pixman` and
   (`mem < 2.5 GiB` or `t_frame > 6 ms`); else FULL.

**Runtime guard:** the compositor records presentation timestamps during every animation. If two
consecutive animations miss more than 25 % of their frames, it drops one tier for the rest of the
session and says so once in a toast ("Animations reduced to keep STRATA responsive — Settings ›
Performance"). On battery ≤ 20 % the session drops to LITE. The user can pin a tier manually.

**Also driven by low-end mode** (done in Phase 6, [APPS.md](APPS.md) §5): GTK
`gtk-enable-animations=false` (Firefox follows it for `prefers-reduced-motion`), mpv's `fast`
profile, the window close fade only in FULL, zram `lz4` and a larger PipeWire quantum on
single-core/Atom CPUs, fewer QtWebEngine renderer processes below 1.5 GB of RAM.

---

## 8. Scaling, density and small screens

* **Scale:** chosen per output from EDID physical size: < 130 dpi → 1.0, < 170 → 1.25,
  < 200 → 1.5, ≥ 200 → 2.0. Fractional scales use wp-fractional-scale-v1. With the pixman
  renderer, non-integer scales are offered but not auto-selected, because the compositor would
  have to resample buffers from clients that are not scale-aware (a CPU cost; see trade-off T6).
* **Compact density** (auto when the logical height is < 700 px, e.g. 1024×600): Spine 30 px,
  ridge 20 px, row 22 px, lens width 90 %, Context/System strata 280 px. The time readout
  collapses into one line `14:32` shown vertically.
* **Text scale** (accessibility) multiplies only font sizes (100–200 %), and the layout grows
  with it. Readouts never truncate time or battery; the Spine widens instead.

---

## 9. Accessibility

* **Keyboard:** 100 % of shell functions are reachable by keyboard; focus is always visible as
  the accent bar. Tab order follows the visual order.
* **Screen reader:** shell surfaces expose an ATK/AT-SPI tree (lens rows, Spine readouts, panels,
  toasts as `notification` role). Orca is preinstalled, off by default, toggled by Super+Alt+S
  (also on the first-run card and in the greeter). Cost: see trade-off T3.
* **Contrast:** all information-bearing text ≥ 4.5:1 (most ≥ 6:1); High Contrast variant.
* **Motion:** "Reduce motion" = STILL tier for animations, independent of the other tier settings.
* **Sticky keys** (Shift ×5), **slow keys** and **key repeat** are implemented in the compositor
  (wlroots/xkbcommon do not provide them).
* **Magnifier:** compositor zoom 1–8×, following the focus or the pointer (Super+= / Super+−).
* **Cursor:** size 24–64, high-contrast cursor theme.
* Colour is never the only signal: amber/red readouts also change their glyph (`≋` → `≋!`).

---

## 10. Keyboard shortcuts (complete default set)

`Super` = the logo key (◆). On keyboards without one, Alt+Space opens the lens and Ctrl+Alt
replaces Super in every other shortcut (set automatically when no Super key is seen, or by hand
in Settings › Keyboard).

### 10.1 Lens

| Keys | Action |
|---|---|
| **Super** (tap) / **Super+Space** / Alt+Space | open / close the lens |
| Super+V | lens in CLIPBOARD scope |
| Alt+F2 | lens in COMMAND scope (`>`) |
| *type* | search everything |
| ↑ ↓ / Ctrl+P Ctrl+N | move selection |
| Enter | primary action |
| Shift+Enter | secondary action (show in folder / run in terminal / new window) |
| → / ← | open / close the action list of the selected result |
| Tab / Shift+Tab | next / previous scope |
| Alt+1 … Alt+9 | run result n |
| Ctrl+C | copy the selected result's value (math result, path, command) |
| Ctrl+Backspace | clear query |
| Esc | clear query; second Esc closes |

### 10.2 Strata (layers)

| Keys | Action |
|---|---|
| Super+C | Context stratum (windows, levels, related, clipboard) |
| Super+S | System stratum |
| Super+N | System stratum, opened at Notifications |
| Super+Shift+N | dismiss all notifications |
| Super+D | Do Not Disturb on/off |
| Esc | close the top-most open stratum |
| Super+/ or Super+F1 | shortcut map: an overlay that writes each shortcut *next to the element it controls* |

### 10.3 Windows

| Keys | Action |
|---|---|
| Alt+Tab / Alt+Shift+Tab | switch window (MRU, current level first) |
| Alt+` | next window of the same app |
| Super+Tab | flip to the previous window |
| Super+W / Alt+F4 | close window |
| Super+Up | FILL (one window) |
| Super+Left / Super+Right | PAIR: put this window left / right, previous window in the other half |
| Super+X | swap the two halves of a PAIR |
| Super+Alt+Left / Right | move the PAIR divider (5 % steps) |
| Super+Down | float / unfloat |
| Super+F | fullscreen |
| Super+drag / Super+right-drag | move / resize a floating window |

### 10.4 Levels

| Keys | Action |
|---|---|
| Super+Page Up / Page Down (also Super+Ctrl+↑ / ↓) | level up / down |
| Super+1 … 9 | go to level n |
| Super+Shift+1 … 9 | send window to level n |
| Super+Shift+Page Up / Page Down (also Super+Ctrl+Shift+↑ / ↓) | carry window one level up / down |
| F2 (in Context stratum) | rename level |

### 10.5 Apps and session

| Keys | Action |
|---|---|
| Super+Enter | terminal |
| Super+E | files |
| Super+B | web browser |
| Super+, | settings |
| Super+Shift+Esc | task monitor (lens in PROCESS scope: CPU/RAM per app, stop/kill) |
| Ctrl+Alt+Delete | session menu: lock, log out, restart, shut down, task monitor |
| Super+L | lock |
| Print | screenshot tool (area / window / screen, then save / copy) |
| Shift+Print | whole screen to ~/Pictures/Screenshots |
| Alt+Print | focused window to ~/Pictures/Screenshots |
| Super+P | display mode: mirror / extend / external only / built-in only |
| Super+Alt+L | cycle visual mode AUTO → FULL → LITE → STILL |
| Ctrl+Alt+F1 … F6 | switch virtual terminal |
| Media/Fn keys | volume, mute, mic mute, brightness, play/pause/next/prev, Wi-Fi, sleep, keyboard backlight |

### 10.6 Accessibility

| Keys | Action |
|---|---|
| Super+Alt+S | screen reader on/off |
| Super+Alt+C | high contrast on/off |
| Super+Alt+M | reduce motion on/off |
| Super+Alt+= / Super+Alt+− | text size up / down |
| Super+= / Super+− / Super+0 | magnifier in / out / off |
| Shift ×5 | sticky keys on/off |

### 10.7 Inside panels

| Where | Keys |
|---|---|
| Context stratum | ↑↓ move · Enter focus · Del close window · Tab next section · Shift+1…9 send to level · F2 rename level · Esc close |
| System stratum | Tab / Shift+Tab group · arrows within group · Space/Enter toggle · ←/→ slider (Shift = fine) · Del dismiss notification · Esc close |
| Settings | Ctrl+F search · 2-digit number jumps to a category · Alt+← back · Esc clears search |
| Toast | Super+N then Enter = default action, Del = dismiss |

---

## 11. Mouse and touchpad

| Where | Action |
|---|---|
| `◎` (Spine top) | open lens (index when empty) |
| `◧` / level numbers | open Context stratum / go to level; scroll over gauge = level up/down |
| bottom readouts / time | open System stratum at that section; scroll over `◁)` = volume |
| ridge | drag = move a floating window, or drag onto a Spine level number to move it there; double-click = FILL ↔ float; middle-click = close |
| PAIR divider | drag to resize |
| any empty Focus area (no windows on the level) | click = lens index |
| two-finger scroll | normal; three-finger gestures are not used (most 2008-era touchpads cannot report them) |

---

## 12. First run

1. The greeter shows the same lock-screen layout (user list as lens rows).
2. On first login, one card in the Focus stratum shows the three rules from §1.2, with the Spine
   areas highlighted in place as each rule is read. Enter or click dismisses it, and
   Super+/ brings back the shortcut map at any time.
3. The probe result is shown once as a toast: "Visual mode: LITE (software rendering, 2 GB RAM)".
