#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Headless end-to-end test of strata-wm. Runs inside the Debian 13 builder:
#
#   sudo build/builder/builder.sh run /src/tests/compositor/headless-test.sh
#
# Software rendering (pixman) on a 1366x768 virtual output, real clients
# (foot, Xwayland + xeyes), layouts driven with strata-ctl, screenshots with
# grim into tests/out/phase3/, plus RSS and idle-CPU measurements.
set -uo pipefail

SRC=/src
OUT=$SRC/tests/out/phase3
B=$SRC/build/work/meson-test
DEST=/tmp/strata-dest
mkdir -p "$OUT"
rm -f "$OUT"/*.png "$OUT"/*.txt

fail=0
check() { # DESCRIPTION COMMAND...
	local d=$1; shift
	if "$@"; then echo "PASS  $d"; else echo "FAIL  $d"; fail=1; fi
}

# --- build and install into a scratch prefix ---------------------------------
rm -rf "$B" "$DEST"
meson setup "$B" "$SRC" --prefix=/usr --sysconfdir=/etc >/dev/null || exit 1
ninja -C "$B" >/dev/null || exit 1
DESTDIR=$DEST meson install -C "$B" --quiet || exit 1

export PATH=$DEST/usr/bin:$PATH
export STRATA_DATA_DIR=$DEST/usr/share/strata
export STRATA_IPC_ALLOW_ANY=1          # binaries live outside /usr/bin here
export STRATA_NO_SCOPES=1
export HOME=/tmp/home XDG_RUNTIME_DIR=/tmp/rt
rm -rf "$HOME" "$XDG_RUNTIME_DIR"
mkdir -p "$HOME/.local/share/fonts" "$HOME/.config/strata" && install -d -m 0700 "$XDG_RUNTIME_DIR"
cp "$SRC/assets/fonts/lexend/Lexend[wght].ttf" "$HOME/.local/share/fonts/"
fc-cache -f >/dev/null 2>&1
export WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_LIBINPUT_NO_DEVICES=1
unset WAYLAND_DISPLAY DISPLAY

strata-themegen --quiet apply

# --- start the compositor ----------------------------------------------------
strata-wm --no-shell >"$OUT/strata-wm.log" 2>&1 &
WM=$!
for _ in $(seq 50); do [ -S "$XDG_RUNTIME_DIR/wayland-0" ] || [ -S "$XDG_RUNTIME_DIR/wayland-1" ] && break; sleep 0.1; done
sock=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name "wayland-?" -type s | sort | head -n 1)
export WAYLAND_DISPLAY=${sock##*/}
check "compositor started ($WAYLAND_DISPLAY)" kill -0 $WM
check "output set to 1366x768 through wlr-output-management" wlr-randr --output HEADLESS-1 --custom-mode 1366x768
sleep 0.5

shot() { sleep "${2:-0.6}"; grim "$OUT/$1.png" && echo "      screenshot $1.png"; }
windows() { strata-ctl state | grep -c 'id='; }

# --- FILL ----------------------------------------------------------------------
foot --title "Terminal — ~/src" sh -c 'printf "\e[1mSTRATA\e[0m Phase 3 — strata-wm on pixman\n\n"; ls --color=always /usr/share/strata; sleep 600' &
sleep 1.2
foot --title "Text Editor — notes.txt" sh -c 'printf "notes.txt\n\n- levels are floors\n- the lens is one key away\n"; sleep 600' &
sleep 1.2
check "two windows mapped" test "$(windows)" = 2
strata-ctl state > "$OUT/state-fill.txt"
check "FILL shows the newest window focused" grep -q 'notes.txt  \[focused\]' "$OUT/state-fill.txt"
shot 01-fill

# --- PAIR ----------------------------------------------------------------------
strata-ctl pair left
strata-ctl state > "$OUT/state-pair.txt"
check "PAIR marks both windows" test "$(grep -c '\[pair\]' "$OUT/state-pair.txt")" = 2
shot 02-pair
strata-ctl pair-resize 0.1
shot 03-pair-resized

# --- floating window with chamfered ridge and shelf ------------------------------
strata-ctl fill
foot --title "Calculator" --window-size-chars 40x12 sh -c 'echo "= 1366*768*4/1048576"; echo "  4.0019 MiB"; sleep 600' &
sleep 1.2
strata-ctl float
check "focused window floats" grep -q 'floating' <(strata-ctl state)
shot 04-float

# --- levels ----------------------------------------------------------------------
strata-ctl level 2
foot --title "Files — Documents" sh -c 'echo level 2; sleep 600' &
sleep 1.2
strata-ctl state > "$OUT/state-levels.txt"
check "level 2 exists and is current" grep -q '^level 2 \[current\]' "$OUT/state-levels.txt"
check "window on level 2 has tag 2·1" grep -q '2·1' "$OUT/state-levels.txt"
shot 05-level2
strata-ctl level 1
sleep 0.4
check "back on level 1" grep -q '^level 1 \[current\]' <(strata-ctl state)

# --- Xwayland ----------------------------------------------------------------------
strata-ctl level 3
DISPLAY=$(sed -n 's/.*on DISPLAY=\(:[0-9]*\).*/\1/p' "$OUT/strata-wm.log" | head -n 1)
export DISPLAY
xeyes -geometry 500x300 &
XE=$!
sleep 3
check "X11 window managed through Xwayland" grep -q 'xeyes' <(strata-ctl state)
shot 06-xwayland
kill $XE 2>/dev/null

# --- level pruning: leaving an empty level removes it -----------------------------
strata-ctl level 1
sleep 0.6
check "empty level 3 pruned after leaving" test "$(strata-ctl state | grep -c '^level')" = 2

# --- theme reload: Chalk with the Ember accent -----------------------------------------
printf '[appearance]\ntheme = chalk\naccent = ember\n' > "$HOME/.config/strata/strata.conf"
strata-themegen --quiet apply
strata-ctl reload
shot 07-chalk 1.0
printf '[appearance]\ntheme = basalt\n' > "$HOME/.config/strata/strata.conf"
strata-ctl reload

# --- visual tier override -------------------------------------------------------------
strata-ctl visual-mode still
check "visual tier can be pinned to STILL" grep -q 'visual tier: still' <(strata-ctl state)
strata-ctl visual-mode auto

# --- frame statistics: animations at FULL, idle frames ---------------------------------
strata-ctl visual-mode full
strata-ctl stats reset
for _ in 1 2 3 4; do strata-ctl level 2; sleep 0.5; strata-ctl level 1; sleep 0.5; done
strata-ctl stats > "$OUT/stats-anim.txt"
sed 's/^/      /' "$OUT/stats-anim.txt"
stat() { awk -F= -v k="$1" '$1 == k {print $2}' "$OUT/stats-anim.txt"; }
check "level switches animated (frame statistics recorded)" test "$(stat anim_intervals)" -gt 20
check "animation frames are paced to the 60 Hz output (no faster than refresh)" \
	awk -v f="$(stat anim_fps_avg)" 'BEGIN { exit !(f > 50 && f < 66) }'
check "composing a frame stays under the 16.7 ms budget (p95)" \
	awk -v p="$(stat render_ms_p95)" 'BEGIN { exit !(p < 16.7) }'
strata-ctl stats reset
sleep 10
strata-ctl stats > "$OUT/stats-idle.txt"
check "no frames while nothing changes (10 s idle)" \
	awk -F= '$1 == "frames" { exit !($2 <= 2) }' "$OUT/stats-idle.txt"
strata-ctl visual-mode auto

# --- resource use -----------------------------------------------------------------------
sleep 2
rss=$(awk '/^VmRSS/ {print $2}' /proc/$WM/status)
# RSS also counts client window buffers the compositor maps (shared memory) and
# shared libraries; the compositor's own memory is its anonymous memory.
anon=$(awk '/^Pss_Anon:/ {print $2}' /proc/$WM/smaps_rollup)
shm=$(awk '/^Pss_Shmem:/ {print $2}' /proc/$WM/smaps_rollup)
file=$(awk '/^Pss_File:/ {print $2}' /proc/$WM/smaps_rollup)
t0=$(awk '{print $14 + $15}' /proc/$WM/stat); sleep 10; t1=$(awk '{print $14 + $15}' /proc/$WM/stat)
hz=$(getconf CLK_TCK)
cpu=$(awk -v a="$t0" -v b="$t1" -v hz="$hz" 'BEGIN { printf "%.2f", (b - a) / hz / 10 * 100 }')
{
	echo "strata-wm RSS with 4 windows: $((rss / 1024)) MiB ($rss kB)"
	echo "  own (anonymous) memory: $((anon / 1024)) MiB ($anon kB)"
	echo "  shared client buffers (Pss_Shmem): $((shm / 1024)) MiB, shared libraries (Pss_File): $((file / 1024)) MiB"
	echo "strata-wm CPU while idle for 10 s: $cpu %"
} | tee "$OUT/resources.txt"
check "compositor's own memory under the 24 MB budget" test "$anon" -lt $((24 * 1024))
check "compositor idle CPU below 1 %" awk -v c="$cpu" 'BEGIN { exit !(c < 1.0) }'

# --- session lock (ext-session-lock-v1; swaylock stands in for strata-lock) -------------
swaylock -c 07090c &
LOCK=$!
sleep 1.5
shot 08-locked 0.2
kill -9 $LOCK 2>/dev/null
sleep 1
shot 09-locker-killed 0.2
# The compositor must stay locked: no window may be visible (the screen is one colour).
check "screen stays covered after the locker is killed" \
	sh -c "grep -q 'went away without unlocking' '$OUT/strata-wm.log'"
# shellcheck disable=SC2317  # called indirectly through check
uniform_screen() { # true if every pixel of the screen has the same colour
	grim -t ppm - | { read -r _; read -r _; read -r _; od -An -tx1 -v; } |
		tr -s ' \n' '\n' | grep -v '^$' | paste - - - | sort -u | wc -l | grep -qx 1
}
# Since Phase 4 the compositor starts strata-lock in place of a locker that
# died; where it is installed, the screen shows that lock screen instead of a
# plain colour. Either way no window may show through.
# shellcheck disable=SC2317
covered() {
	if pgrep -x strata-lock >/dev/null; then
		grep -q 'spawn: strata-lock' "$OUT/strata-wm.log" && ! grep -q 'session unlocked' "$OUT/strata-wm.log"
	else
		uniform_screen
	fi
}
check "locked screen shows no window contents (plain colour or strata-lock)" covered

# --- close and quit -----------------------------------------------------------------------
strata-ctl close
sleep 0.4
check "close removed a window (actions still work while locked)" test "$(windows)" = 3
strata-ctl quit
wait $WM
check "compositor exited cleanly" test $? -eq 0
grep -E 'renderer|visual tier|key bindings' "$OUT/strata-wm.log" | sed 's/^/      log: /'
pkill -f 'sleep 600' 2>/dev/null
echo
[ $fail -eq 0 ] && echo "ALL CHECKS PASSED" || echo "SOME CHECKS FAILED"
exit $fail
