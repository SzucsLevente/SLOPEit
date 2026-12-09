#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Two screens: each output shows its own level, "level N" on the focused
# output swaps with the output already showing N, a screen switched off hands
# its windows back, and the compositor survives all of it. Runs inside the
# Debian 13 builder after tests/compositor/headless-test.sh has installed
# strata into /tmp/strata-dest:
#
#   build/builder/builder.sh run /src/tests/compositor/multihead-test.sh
#
# Screenshots per output in tests/out/multihead/.
set -uo pipefail

SRC=/src
OUT=$SRC/tests/out/multihead
DEST=/tmp/strata-dest
mkdir -p "$OUT"
rm -f "$OUT"/*.png "$OUT"/*.txt "$OUT"/*.log

fail=0
check() { # DESCRIPTION COMMAND...
	local d=$1; shift
	if "$@"; then echo "PASS  $d"; else echo "FAIL  $d"; fail=1; fi
}
if [ ! -x "$DEST/usr/bin/strata-wm" ]; then
	B=$SRC/build/work/meson-test
	[ -d "$B" ] || meson setup "$B" "$SRC" --prefix=/usr --sysconfdir=/etc >/dev/null || exit 1
	ninja -C "$B" >/dev/null && DESTDIR=$DEST meson install -C "$B" --quiet || exit 1
fi

export PATH=$DEST/usr/bin:$PATH
export STRATA_DATA_DIR=$DEST/usr/share/strata STRATA_IPC_ALLOW_ANY=1 STRATA_NO_SCOPES=1
export HOME=/tmp/home-mh XDG_RUNTIME_DIR=/tmp/rt-mh
rm -rf "$HOME" "$XDG_RUNTIME_DIR"
mkdir -p "$HOME/.config/strata" && install -d -m 0700 "$XDG_RUNTIME_DIR"
export WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=2 WLR_LIBINPUT_NO_DEVICES=1
unset WAYLAND_DISPLAY DISPLAY
strata-themegen --quiet apply

strata-wm --no-shell >"$OUT/strata-wm.log" 2>&1 &
WM=$!
for _ in $(seq 50); do [ -S "$XDG_RUNTIME_DIR/wayland-0" ] && break; sleep 0.1; done
export WAYLAND_DISPLAY=wayland-0
check "compositor started with two outputs" sh -c "wlr-randr | grep -c '^HEADLESS' | grep -qx 2"
# A laptop panel and a projector beside it.
wlr-randr --output HEADLESS-1 --custom-mode 1366x768 --pos 0,0
wlr-randr --output HEADLESS-2 --custom-mode 1024x768 --pos 1366,0
sleep 0.5
levels() { strata-ctl state | grep -c '^level'; }
windows() { strata-ctl state | grep -c 'id='; }
shot() { # screenshots of every enabled output
	sleep 0.6
	for o in $(wlr-randr | awk '/^HEADLESS/ {n = $1} /Enabled: yes/ {print n}'); do grim -o "$o" "$OUT/$1-$o.png"; done
	echo "      screenshots $1"
}

# Outputs take the free levels in the order the backend announces them; the
# window opens on the level of the focused output.
foot --title "first window" sh -c 'echo first; sleep 600' &
sleep 1.5
check "first window mapped" test "$(windows)" = 1
strata-ctl state > "$OUT/state-start.txt"
check "each output shows its own level (two levels exist)" test "$(levels)" -ge 2
here=$(sed -n 's/^level \([0-9]*\) \[current\].*/\1/p' "$OUT/state-start.txt")
other=$((3 - here))
check "the first window is on the focused output's level" grep -q "${here}·1.*first window" "$OUT/state-start.txt"
shot 01-start

# Asking the focused output for the level the other output shows swaps the two
# levels between the outputs instead of showing one level twice.
strata-ctl level $other
sleep 0.5
foot --title "second window" sh -c 'echo second; sleep 600' &
sleep 1.5
strata-ctl state > "$OUT/state-swapped.txt"
check "the other output's level is current after the swap" grep -q "^level $other \[current\]" "$OUT/state-swapped.txt"
check "the new window opened on that level" grep -q "${other}·1.*second window" "$OUT/state-swapped.txt"
check "the first window kept its level" grep -q "${here}·1.*first window" "$OUT/state-swapped.txt"
check "two levels, no duplicate" test "$(levels)" = 2
shot 02-swapped

# Switch the second screen off and on again: nothing is lost.
wlr-randr --output HEADLESS-2 --off
sleep 0.8
check "a screen switched off keeps every window" test "$(windows)" = 2
check "compositor alive with one screen" kill -0 $WM
shot 03-one-screen
wlr-randr --output HEADLESS-2 --on --pos 1366,0
sleep 0.8
check "the screen comes back" sh -c "wlr-randr | awk '/^HEADLESS/ {n = \$1} n == \"HEADLESS-2\" && /Enabled: yes/ {f = 1} END {exit !f}'"
check "still every window" test "$(windows)" = 2
shot 04-back

# Moving a window between levels while two screens are up.
strata-ctl send $here
sleep 0.5
check "a window can be sent to the level on the other screen" \
	sh -c "strata-ctl state | grep -q '${here}·[12].*second window'"
strata-ctl quit
wait $WM
check "compositor exited cleanly" test $? -eq 0
pkill -f 'sleep 600' 2>/dev/null
echo
[ $fail -eq 0 ] && echo "ALL CHECKS PASSED" || echo "SOME CHECKS FAILED"
exit $fail
