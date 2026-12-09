#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Headless test of Phase 5: Settings, the installer window, strata-admin,
# per-output display configuration, and the shell following strata.conf.
# Runs inside the Debian 13 builder:
#
#   build/builder/builder.sh run /src/tests/settings/headless-test.sh
#
# The installer's disk work is tested in QEMU (tests/qemu/install-test.py);
# here its window runs against a stand-in backend.
set -uo pipefail

SRC=/src
OUT=$SRC/tests/out/phase5
B=$SRC/build/work/meson-test5${SAN:+-san}
DEST=/tmp/strata-dest
mkdir -p "$OUT"
rm -f "$OUT"/*.png "$OUT"/*.txt "$OUT"/*.log

fail=0
check() { local d=$1; shift; if "$@"; then echo "PASS  $d"; else echo "FAIL  $d"; fail=1; fi; }
wait_for() { local n=$(( $1 * 10 )); shift; for _ in $(seq "$n"); do "$@" && return 0; sleep 0.1; done; return 1; }

rm -rf "$DEST"
[ -d "$B" ] || meson setup "$B" "$SRC" --prefix=/usr --sysconfdir=/etc \
	${SAN:+-Db_sanitize=address,undefined -Db_lundef=false} >/dev/null || exit 1
ninja -C "$B" >/dev/null || exit 1
DESTDIR=$DEST meson install -C "$B" --quiet || exit 1
export ASAN_OPTIONS=detect_leaks=0

# ---------------------------------------------------------------- strata-admin
# Run as root in a private copy of /etc (and its own hostname), so the
# builder is not changed: the verbs edit passwd, groups, greetd and hosts.
admin_tests() {
	set -u
	A=$DEST/usr/libexec/strata/strata-admin
	mkdir -p /etc/greetd
	printf '[terminal]\nvt = 1\n\n[default_session]\ncommand = "strata-wm --greeter"\nuser = "_greetd"\n\n# Live system only: log in the live user without a password prompt.\n[initial_session]\ncommand = "strata-session"\nuser = "strata"\n' > /etc/greetd/strata.toml
	check "admin: refuses an unknown verb" sh -c "! $A reboot-now >/dev/null 2>&1"
	check "admin: refuses a bad user name" sh -c "! echo pw | $A user-add 'Bad Name' 'X' standard >/dev/null 2>&1"
	check "admin: adds a person (password from stdin)" sh -c "echo 'Secret-123' | $A user-add dana 'Dana Kim' standard >/dev/null"
	check "admin: the account exists with its full name" sh -c "getent passwd dana | grep -q 'Dana Kim'"
	check "admin: password set (shadow has a hash)" sh -c "getent shadow dana | cut -d: -f2 | grep -q '^\\\$'"
	check "admin: makes them an administrator" sh -c "$A user-admin dana on && id -nG dana | grep -qw sudo"
	check "admin: and standard again" sh -c "$A user-admin dana off && ! id -nG dana | grep -qw sudo"
	check "admin: autologin for dana replaces the live section" sh -c \
		"$A autologin dana && grep -q 'user = \"dana\"' /etc/greetd/strata.toml && ! grep -q 'user = \"strata\"' /etc/greetd/strata.toml && [ \$(grep -c initial_session /etc/greetd/strata.toml) = 1 ]"
	check "admin: autologin off removes it" sh -c "$A autologin off && ! grep -q initial_session /etc/greetd/strata.toml && grep -q default_session /etc/greetd/strata.toml"
	check "admin: refuses system accounts" sh -c "! $A user-del daemon >/dev/null 2>&1 && ! $A autologin root >/dev/null 2>&1"
	check "admin: renames the computer (hostname + hosts)" sh -c "$A hostname test-pc >/dev/null && grep -qx test-pc /etc/hostname && grep -q '127.0.1.1.*test-pc' /etc/hosts && [ \$(hostname) = test-pc ]"
	check "admin: refuses a bad computer name" sh -c "! $A hostname '-bad name' >/dev/null 2>&1"
	check "admin: refuses packages outside software.list" sh -c "STRATA_SOFTWARE_LIST=$DEST/usr/share/strata/software.list $A apt-install openssh-server 2>&1 | grep -q 'not offered'"
	check "admin: app-install takes one well-formed package name" sh -c "! $A app-install 'x;reboot' >/dev/null 2>&1 && ! $A app-install gimp inkscape >/dev/null 2>&1"
	check "admin: removes the person" sh -c "$A user-del dana remove-home >/dev/null && ! getent passwd dana >/dev/null"
}
cp -a /etc /tmp/etc.test
export -f admin_tests check
export DEST
unshare -u -- bash -c 'mount --bind /tmp/etc.test /etc && admin_tests' 2>&1 | tee "$OUT/admin.txt"
grep -q '^FAIL' "$OUT/admin.txt" && fail=1

# ---------------------------------------------------------------- the session
export PATH=$DEST/usr/bin:$DEST/usr/libexec/strata:$PATH
export STRATA_DATA_DIR=$DEST/usr/share/strata STRATA_IPC_ALLOW_ANY=1 STRATA_NO_SCOPES=1 STRATA_NO_FIRSTRUN=1
export HOME=/tmp/home XDG_RUNTIME_DIR=/tmp/rt GDK_BACKEND=wayland
rm -rf "$HOME" "$XDG_RUNTIME_DIR"
mkdir -p "$HOME/.local/share/fonts" "$HOME/.config/strata" && install -d -m 0700 "$XDG_RUNTIME_DIR"
cp "$SRC/assets/fonts/lexend/Lexend[wght].ttf" "$HOME/.local/share/fonts/"
fc-cache -f >/dev/null 2>&1
export WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=2 WLR_LIBINPUT_NO_DEVICES=1
unset WAYLAND_DISPLAY DISPLAY
strata-themegen --quiet apply

session() {
strata-wm --no-shell >"$OUT/strata-wm.log" 2>&1 &
WM=$!
wait_for 5 sh -c 'ls "$XDG_RUNTIME_DIR"/wayland-? >/dev/null 2>&1'
export WAYLAND_DISPLAY=$(basename "$(ls "$XDG_RUNTIME_DIR"/wayland-? | head -n 1)")
shot() { sleep "${2:-1.0}"; grim -o HEADLESS-1 "$OUT/$1.png" && echo "      screenshot $1.png"; }
mode_of() { wlr-randr --json | python3 -c "
import json, sys
o = {x['name']: x for x in json.load(sys.stdin)}[sys.argv[1]]
m = [m for m in o['modes'] if m.get('current')]
if not o['enabled'] or not m:
    print('off en=False')
else:
    print('%dx%d@%d,%d en=%s s=%.2f' % (m[0]['width'], m[0]['height'], o['position']['x'], o['position']['y'], o['enabled'], o['scale']))
" "$1"; }

# --- per-output configuration (Settings > Display writes these keys)
wlr-randr --output HEADLESS-1 --custom-mode 1366x768 --output HEADLESS-2 --custom-mode 1024x768 >/dev/null
printf '[output:HEADLESS-1]\nmode = 1280x800\nposition = 0,0\n\n[output:HEADLESS-2]\nmode = 1024x600\nposition = 1280,0\n' > "$HOME/.config/strata/strata.conf"
strata-ctl reload
export -f mode_of
check "reload applies [output:*] modes and positions" wait_for 3 bash -c \
	'[ "$(mode_of HEADLESS-1)" = "1280x800@0,0 en=True s=1.00" ] && [ "$(mode_of HEADLESS-2)" = "1024x600@1280,0 en=True s=1.00" ]'
printf '[output:HEADLESS-2]\nenabled = false\n' > "$HOME/.config/strata/strata.conf"
strata-ctl reload
check "enabled = false turns a screen off" wait_for 3 bash -c 'mode_of HEADLESS-2 | grep -q "en=False"'
printf '[output:HEADLESS-1]\nenabled = false\n\n[output:HEADLESS-2]\nenabled = false\n' > "$HOME/.config/strata/strata.conf"
strata-ctl reload
check "the last screen is never turned off (both disabled: one stays)" wait_for 3 bash -c \
	'[ "$( (mode_of HEADLESS-1; mode_of HEADLESS-2) | grep -c "en=True")" = 1 ]'
: > "$HOME/.config/strata/strata.conf"
strata-ctl reload
wlr-randr --output HEADLESS-2 --on --pos 1366,0 >/dev/null 2>&1
check "a screen switched off comes back on at its position" wait_for 3 bash -c 'mode_of HEADLESS-2 | grep -q "@1366,0 en=True"'
wlr-randr --output HEADLESS-1 --custom-mode 1366x768 >/dev/null
wlr-randr --output HEADLESS-2 --off >/dev/null
kill -0 $WM && check "compositor survived output changes" true || check "compositor survived output changes" false

# --- the shell follows strata.conf
strata-shell >"$OUT/strata-shell.log" 2>&1 &
SH=$!
sleep 2
printf '[appearance]\ntheme = chalk\n\n[clock]\nformat = 12h\n\n[session]\nlock-after = 3\n' > "$HOME/.config/strata/strata.conf"
sleep 1.2
shot 01-shell-follows-chalk-12h
check "shell re-themed itself from strata.conf (light Spine)" python3 - "$OUT/01-shell-follows-chalk-12h.png" <<'PY'
import sys, zlib, struct
d = open(sys.argv[1], "rb").read()
# Decode the PNG (8-bit RGB/RGBA, filter types handled) and sample the Spine at x=10, y=400.
pos, w, h, ctype, data = 8, 0, 0, 0, b""
while pos < len(d):
    n, t = struct.unpack(">I4s", d[pos:pos + 8]); body = d[pos + 8:pos + 8 + n]; pos += 12 + n
    if t == b"IHDR": w, h, _, ctype = struct.unpack(">IIBB", body[:10])
    if t == b"IDAT": data += body
raw = zlib.decompress(data); bpp = 4 if ctype == 6 else 3; stride = w * bpp
prev = bytearray(stride); rows = []
for y in range(h):
    f = raw[y * (stride + 1)]; line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
    for i in range(stride):
        a = line[i - bpp] if i >= bpp else 0; b = prev[i]; c = prev[i - bpp] if i >= bpp else 0
        if f == 1: line[i] = (line[i] + a) & 255
        elif f == 2: line[i] = (line[i] + b) & 255
        elif f == 3: line[i] = (line[i] + (a + b) // 2) & 255
        elif f == 4:
            p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
            line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
    rows.append(line); prev = line
px = rows[400][10 * bpp:10 * bpp + 3]
sys.exit(0 if sum(px) / 3 > 150 else 1)
PY
kill -0 $SH && check "shell still running after the config change" true || check "shell still running" false
: > "$HOME/.config/strata/strata.conf"
printf '[appearance]\ncursor-size = 48\n' > "$HOME/.config/strata/strata.conf"
strata-ctl reload
sleep 0.5
check "cursor size change on reload keeps the compositor up" kill -0 $WM
: > "$HOME/.config/strata/strata.conf"
strata-ctl reload

# --- Settings: every page
export STRATA_SOFTWARE_LIST=$DEST/usr/share/strata/software.list
strata-settings --page performance >"$OUT/strata-settings.log" 2>&1 &
check "Settings window opened" wait_for 8 sh -c 'strata-ctl state | grep -q "Settings"'
n=2
for p in network bluetooth display sound appearance performance keyboard accessibility power printers users updates software datetime about; do
	strata-settings --page $p
	shot "$(printf '%02d' $n)-settings-$p" 1.2
	n=$((n + 1))
done
check "a second strata-settings goes to the running window" sh -c '[ "$(strata-ctl state | grep -c Settings)" = 1 ]'
wtype -M ctrl f -m ctrl; sleep 0.3; wtype "contrast"; sleep 0.8
shot 17-settings-search 0.3
wtype -k Escape; sleep 0.3
wtype -k Tab; wtype -k Escape; sleep 0.2
# Page numbers jump: focus the sidebar, type 0 6.
wtype "06"; sleep 0.8
shot 18-settings-number-jump 0.3
SET=$(pgrep -x strata-settings)
grep -E 'VmRSS' /proc/$SET/status > "$OUT/settings-memory.txt"
rss=$(awk '/VmRSS/ {print $2}' /proc/$SET/status)
echo "strata-settings RSS ${rss} kB" | tee -a "$OUT/settings-memory.txt"
[ -z "${SAN:-}" ] && check "Settings RSS under 60 MB" test "$rss" -lt 61440
# GTK blinks a focused text cursor for 10 s after the last key, then stops.
sleep 11
t0=$(awk '{print $14 + $15}' /proc/$SET/stat); sleep 5; t1=$(awk '{print $14 + $15}' /proc/$SET/stat)
echo "strata-settings: $((t1 - t0)) CPU ticks in 5 s idle" | tee -a "$OUT/settings-memory.txt"
check "Settings idle: <= 2 CPU ticks in 5 s" test $((t1 - t0)) -le 2
kill $SET

# --- the installer window, against a stand-in backend
cat > /tmp/fake-backend <<'EOF'
#!/bin/sh
case "$1" in
disks) echo "/dev/sda|250059350016|ST3250310AS|sata|0"; echo "/dev/sdb|500107862016|WDC WD5000AAKS|sata|180000000000" ;;
parts) [ "$2" = /dev/sdb ] && echo "/dev/sdb2|320000000000|ntfs|Data" ;;
install) cat >/dev/null; for p in 2 10 40 70 90 100; do echo "P $p step $p"; sleep 0.2; done ;;
esac
EOF
chmod +x /tmp/fake-backend
for p in welcome keyboard disk you; do
	STRATA_INSTALL_BACKEND=/tmp/fake-backend strata-install --page $p >"$OUT/strata-install.log" 2>&1 &
	IN=$!
	sleep 2.5
	shot "$(printf '%02d' $n)-install-$p" 0.2
	n=$((n + 1))
	kill $IN 2>/dev/null
	wait $IN 2>/dev/null
done
check "installer window ran against the stand-in backend" grep -qv 'CRITICAL' "$OUT/strata-install.log"

kill -0 $SH && kill $SH
kill $WM
wait $WM 2>/dev/null
}

export -f session check wait_for
export OUT SRC
dbus-run-session -- bash -c 'session; exit $fail' 2>&1 | grep -v -e 'SOURCE_DATE_EPOCH' -e 'Failed to set fd limit'
[ "${PIPESTATUS[0]}" = 0 ] || fail=1
for f in "$OUT"/*.log; do
	if grep -q -e 'ERROR: AddressSanitizer' -e 'runtime error' "$f"; then echo "FAIL  sanitizer report in ${f##*/}"; fail=1; fi
done
echo
[ $fail = 0 ] && echo "ALL CHECKS PASSED" || echo "SOME CHECKS FAILED"
exit $fail
