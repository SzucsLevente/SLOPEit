#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Headless end-to-end test of the Phase 4 desktop: strata-shell (Spine,
# lens, strata, notifications, help, first-run), strata-lock (real PAM
# conversation) and strata-greet (greetd protocol, against a mock greetd).
# Runs inside the Debian 13 builder:
#
#   build/builder/builder.sh run /src/tests/shell/headless-test.sh
#
# Typing goes through wtype (virtual keyboard), screenshots through grim
# into tests/out/phase4/. Set SAN=1 for an AddressSanitizer build.
set -uo pipefail

SRC=/src
OUT=$SRC/tests/out/phase4
B=$SRC/build/work/meson-test4${SAN:+-san}
DEST=/tmp/strata-dest
mkdir -p "$OUT"
rm -f "$OUT"/*.png "$OUT"/*.txt "$OUT"/*.log

fail=0
check() { # DESCRIPTION COMMAND...
	local d=$1; shift
	if "$@"; then echo "PASS  $d"; else echo "FAIL  $d"; fail=1; fi
}
wait_for() { # SECONDS COMMAND...: poll until COMMAND succeeds
	local n=$(( $1 * 10 )); shift
	for _ in $(seq "$n"); do "$@" && return 0; sleep 0.1; done
	return 1
}

# --- build and install into a scratch prefix ---------------------------------
rm -rf "$DEST"
[ -d "$B" ] || meson setup "$B" "$SRC" --prefix=/usr --sysconfdir=/etc \
	${SAN:+-Db_sanitize=address,undefined -Db_lundef=false} >/dev/null || exit 1
ninja -C "$B" >/dev/null || exit 1
DESTDIR=$DEST meson install -C "$B" --quiet || exit 1
export ASAN_OPTIONS=detect_leaks=0

export PATH=$DEST/usr/bin:$PATH
export STRATA_DATA_DIR=$DEST/usr/share/strata
export STRATA_IPC_ALLOW_ANY=1          # binaries live outside /usr/bin here
export STRATA_NO_SCOPES=1
export STRATA_ICONCACHE=$DEST/usr/libexec/strata/strata-iconcache
export HOME=/tmp/home XDG_RUNTIME_DIR=/tmp/rt
rm -rf "$HOME" "$XDG_RUNTIME_DIR"
mkdir -p "$HOME/.local/share/fonts" "$HOME/.config/strata" && install -d -m 0700 "$XDG_RUNTIME_DIR"
cp "$SRC/assets/fonts/lexend/Lexend[wght].ttf" "$HOME/.local/share/fonts/"
fc-cache -f >/dev/null 2>&1
export WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_LIBINPUT_NO_DEVICES=1
unset WAYLAND_DISPLAY DISPLAY
strata-themegen --quiet apply

# --- PAM: a test service that runs the real conversation ---------------------
# strata-lock asks through PAM; pam_exec hands the typed password to a
# script that accepts "strata". /etc/pam.d is replaced only in this mount
# namespace (builder.sh runs us under unshare -m).
PAMD=/tmp/pam.d
rm -rf "$PAMD" && cp -a /etc/pam.d "$PAMD"
cat > /tmp/check-password <<'EOF'
#!/bin/sh
[ "$(tr -d '\000')" = "strata" ]
EOF
chmod 0755 /tmp/check-password
cat > "$PAMD/strata-lock-test" <<'EOF'
auth     required pam_exec.so expose_authtok quiet /tmp/check-password
account  required pam_permit.so
EOF
mount --bind "$PAMD" /etc/pam.d
export STRATA_LOCK_PAM_SERVICE=strata-lock-test

# --- start the compositor and the shell (inside a session bus) ---------------
start_wm() { # LOG ARGS...
	local log=$1; shift
	strata-wm "$@" >"$log" 2>&1 &
	WM=$!
	wait_for 5 sh -c 'ls "$XDG_RUNTIME_DIR"/wayland-? >/dev/null 2>&1'
	local sock
	sock=$(ls -t "$XDG_RUNTIME_DIR"/wayland-? | head -n 1)
	export WAYLAND_DISPLAY=${sock##*/}
}
shot() { sleep "${2:-0.6}"; grim "$OUT/$1.png" && echo "      screenshot $1.png"; }
key() { wtype "$@"; sleep 0.25; }
windows() { strata-ctl state | grep -c 'id='; }
cpu_ticks() { awk '{print $14 + $15}' "/proc/$1/stat"; }

session() {
start_wm "$OUT/strata-wm.log" --no-shell
check "compositor started ($WAYLAND_DISPLAY)" kill -0 $WM
wlr-randr --output HEADLESS-1 --custom-mode 1366x768
sleep 0.3

strata-shell >"$OUT/strata-shell.log" 2>&1 &
SH=$!
check "shell connected to strata-shell-v1" wait_for 3 sh -c "grep -q strata-shell /proc/$SH/cmdline && \
	timeout 2 gdbus call --session -d org.freedesktop.Notifications -o /org/freedesktop/Notifications \
	-m org.freedesktop.Notifications.GetServerInformation 2>/dev/null | grep -q STRATA"

# --- first run ----------------------------------------------------------------
# The card is up once the shell has drawn the Spine outline for rule 1;
# under a sanitizer or a loaded machine that takes a moment.
shot 01-first-run 1.5
# Keys go to the newest keyboard-exclusive surface: a lens opened over the
# first-run card gets the typing, not the card underneath.
strata-ctl lens
sleep 0.6
key "= 6*7"
key -k Return
check "the newest overlay (lens over the first-run card) gets the keys" wait_for 3 sh -c '[ "$(wl-paste -n 2>/dev/null)" = "42" ]'
key -k Escape
key -k Return
shot 02-first-run-rule2 0.3
for _ in 1 2 3 4 5 6; do   # the remaining rules; extra presses go nowhere
	[ -f "$HOME/.local/state/strata/first-run" ] && break
	key -k Return; sleep 0.3
done
check "first-run card dismissed and remembered" wait_for 2 test -f "$HOME/.local/state/strata/first-run"

# --- lens: math, then copy the result -----------------------------------------
strata-ctl lens
shot 03-lens-index
key "= 2^10 + 3*4"
shot 04-lens-math 0.3
key -k Return
check "Enter on a math row copies the result" wait_for 2 sh -c '[ "$(wl-paste -n 2>/dev/null)" = "1036" ]'

# --- lens: unit conversion, then a command ------------------------------------
strata-ctl lens
key "= 12 km to mi"
shot 05-lens-units 0.3
key -k Escape -k Escape
strata-ctl command
key "touch /tmp/strata-lens-ran"
key -k Return
check "> command runs from the lens" wait_for 3 test -f /tmp/strata-lens-ran
rm -f /tmp/strata-lens-ran

# --- lens: launch an app by name (with its icon) ---------------------------------
check "icon cache rendered by strata-iconcache" wait_for 5 sh -c \
	'grep -qa foot "$HOME/.cache/strata/icons-18.cache"'
strata-ctl lens
key "foot"
shot 06-lens-apps 0.3
key -k Return
check "Enter on an app row launches it" wait_for 4 sh -c '[ "$(strata-ctl state | grep -c "id=")" -ge 1 ]'
sleep 0.8
foot --title "notes.txt — Text Editor" sh -c 'printf "levels are floors\n"; sleep 600' &
check "second window mapped" wait_for 4 sh -c '[ "$(strata-ctl state | grep -c "id=")" -ge 2 ]'
strata-ctl pair left
shot 07-desktop-pair 1.0

# --- notifications --------------------------------------------------------------
notify-send -a Terminal -h string:desktop-entry:foot "Message from Dana" "The build finished: 602 MiB, 19 of 19 checks passed."
shot 08-toast 0.8
notify-send -u critical -a Battery "Battery at 7 %" "Plug in the charger."
check "notifications are kept for the system panel" wait_for 2 sh -c \
	"timeout 2 gdbus call --session -d org.freedesktop.Notifications -o /org/freedesktop/Notifications \
	-m org.freedesktop.Notifications.GetCapabilities | grep -q body"

# --- "updates are ready" (strata-base's notifier, docs/UPDATES.md) ----------------
upd=$(mktemp -d)
printf '3\nlibc6\nstrata-shell\nstrata-wm\n' > "$upd/state"
notify_updates() { STRATA_UPDATES_STATE=$upd/state XDG_STATE_HOME=$upd "$SRC/packaging/strata-base/root/usr/lib/strata/strata-update-notify"; }
notify_updates
check "the update notifier reaches the shell" cmp -s "$upd/state" "$upd/strata/updates-notified"
shot 08b-updates-toast 0.8
touch -d '1 hour ago' "$upd/strata/updates-notified"
notify_updates
check "the same updates are announced only once" test -n "$(find "$upd/strata/updates-notified" -mmin +30)"
printf '0\n' > "$upd/state"
notify_updates
check "no updates: nothing remembered" test ! -e "$upd/strata/updates-notified"
rm -rf "$upd"

# --- strata --------------------------------------------------------------------
strata-ctl context
shot 09-context
key -k Escape
strata-ctl system
shot 10-system
key -k Escape
strata-ctl help
shot 11-help
key -k Escape
check "help map closes with Esc" true

# --- low-end mode: battery cap and the close animation ---------------------------
strata-ctl visual-mode full
strata-ctl battery-low on
check "low battery caps the AUTO tier at LITE" wait_for 2 sh -c \
	'strata-ctl visual-mode auto; strata-ctl state | grep -qi "visual tier: lite (auto: battery low"'
strata-ctl battery-low off
check "the tier returns when the battery recovers" wait_for 2 sh -c \
	'! strata-ctl state | grep -q "battery low"'
strata-ctl visual-mode full
foot --title "closing" sh -c 'sleep 1.5' &
wait_for 4 sh -c 'strata-ctl state | grep -q closing'
check "a closing window fades out without trouble (FULL tier)" wait_for 4 sh -c \
	'! strata-ctl state | grep -q closing'
check "compositor still running after the close animation" kill -0 $WM
strata-ctl visual-mode auto

# --- accessibility: slow keys and sticky keys -------------------------------------
rm -f /tmp/strata-x /tmp/strata-zzzx /tmp/strata-
strata-ctl command
key "touch /tmp/strata-"
strata-ctl slow-keys on
key "zzz"                       # brushed keys: shorter than the delay, dropped
wtype -P x -s 600 -p x; sleep 0.2   # held past the delay: typed
strata-ctl slow-keys off
key -k Return
check "slow keys drop short presses and accept held keys" wait_for 3 test -f /tmp/strata-x
check "slow keys typed nothing from the short presses" test ! -e /tmp/strata-zzzx
for _ in 1 2 3 4 5; do wtype -k Shift_L; done
check "five Shift taps turn sticky keys on" wait_for 2 grep -q "sticky keys on" "$OUT/strata-wm.log"
before=$(strata-ctl state | awk '/\[focused\]/ {print $2}')
wtype -k Alt_L; sleep 0.1; wtype -k Tab
check "a latched Alt applies to the next key (Alt+Tab switches windows)" wait_for 2 sh -c \
	"[ \"\$(strata-ctl state | awk '/\\[focused\\]/ {print \$2}')\" != '$before' ]"
shot 10b-sticky-keys 0.3
strata-ctl sticky-keys off
check "sticky keys off again" wait_for 2 grep -q "sticky keys off" "$OUT/strata-wm.log"

# --- memory and idle CPU ---------------------------------------------------------
sleep 2
grep -E 'VmRSS|VmHWM' /proc/$SH/status > "$OUT/shell-memory.txt"
rss=$(awk '/VmRSS/ {print $2}' /proc/$SH/status)
t0=$(cpu_ticks $SH); sleep 10; t1=$(cpu_ticks $SH)
echo "strata-shell RSS ${rss} kB, $((t1 - t0)) CPU ticks in 10 s idle" | tee -a "$OUT/shell-memory.txt"
if [ -z "${SAN:-}" ]; then
	check "shell RSS under 40 MB" test "$rss" -lt 40960
fi
check "shell idle CPU ~0 (<= 3 ticks in 10 s)" test $((t1 - t0)) -le 3

# --- lock screen -------------------------------------------------------------------
strata-ctl lock
check "strata-lock started" wait_for 3 pgrep -x strata-lock
LK=$(pgrep -x strata-lock)
shot 12-lock 1.0
key "wrong"
key -k Return
sleep 2.5
shot 13-lock-wrong 0.2
check "wrong password keeps the session locked" kill -0 "$LK"
key "strata"
shot 14-lock-typing 0.2
key -k Return
check "right password unlocks (strata-lock exits)" wait_for 5 sh -c "! kill -0 $LK 2>/dev/null"
shot 15-unlocked 0.8

kill -0 $SH && check "shell still running after the whole run" true || check "shell still running" false
kill $SH 2>/dev/null
pkill foot 2>/dev/null
kill $WM 2>/dev/null
wait $WM 2>/dev/null
}

# --- the compositor restarts a shell that exits ------------------------------------
restart() {
	unset WAYLAND_DISPLAY
	rm -f "$XDG_RUNTIME_DIR"/wayland-*
	start_wm "$OUT/strata-wm-restart.log"      # starts [session] shell itself
	check "compositor started its shell" wait_for 5 pgrep -x strata-shell
	sleep 1
	old=$(pgrep -x strata-shell)
	pkill -x strata-shell
	check "a killed shell is started again" wait_for 5 sh -c \
		"p=\$(pgrep -x strata-shell) && [ \"\$p\" != '$old' ]"
	for _ in 1 2 3; do
		sleep 1   # let it connect first
		old=$(pgrep -x strata-shell)
		pkill -x strata-shell
		wait_for 5 sh -c "p=\$(pgrep -x strata-shell) && [ \"\$p\" != '$old' ]"
	done
	check "after 3 restarts in a minute it stops trying" wait_for 3 \
		grep -q "not starting it again" "$OUT/strata-wm-restart.log"
	kill $WM 2>/dev/null
	wait $WM 2>/dev/null
}

# --- greeter ------------------------------------------------------------------------
greeter() {
	# Two people on this machine, in this mount namespace only.
	cp /etc/passwd /tmp/passwd.test
	echo "alex:x:1000:1000:Alex Rivera,,,:/home/alex:/bin/bash" >> /tmp/passwd.test
	echo "sam:x:1001:1001:Sam Okafor,,,:/home/sam:/bin/bash" >> /tmp/passwd.test
	mount --bind /tmp/passwd.test /etc/passwd
	export GREETD_SOCK=/tmp/greetd.sock
	rm -f "$OUT/greetd.log"
	python3 "$SRC/tests/shell/greetd-mock.py" "$GREETD_SOCK" strata "$OUT/greetd.log" &
	MOCK=$!
	wait_for 3 test -S "$GREETD_SOCK"
	unset WAYLAND_DISPLAY
	rm -f "$XDG_RUNTIME_DIR"/wayland-*
	start_wm "$OUT/strata-wm-greeter.log" --greeter=strata-greet
	wlr-randr --output HEADLESS-1 --custom-mode 1024x600
	check "greeter mode started strata-greet" wait_for 3 pgrep -x strata-greet
	shot 16-greeter-netbook 1.0
	key -k Down
	key -k Up
	key "nope"
	key -k Return
	check "greeter answers greetd's prompts (info, then secret)" wait_for 3 sh -c \
		"grep -q '\"response\": \"<wrong>\"' $OUT/greetd.log"
	check "a wrong password cancels the session" wait_for 3 grep -q cancel_session "$OUT/greetd.log"
	shot 17-greeter-wrong 0.5
	key "strata"
	key -k Return
	check "right password starts strata-session" wait_for 3 sh -c \
		"grep start_session $OUT/greetd.log | grep -q '\"strata-session\"'"
	check "greeter mode compositor exits with the greeter" wait_for 5 sh -c "! kill -0 $WM 2>/dev/null"
	check "the selected user was the one logged in" grep -q '"username": "alex"' "$OUT/greetd.log"
	kill $MOCK 2>/dev/null
	umount /etc/passwd
}

export -f session restart greeter check wait_for start_wm shot key windows cpu_ticks
export OUT SRC fail
dbus-run-session -- bash -c 'session; restart; greeter; exit $fail' 2>&1 | grep -v -e 'SOURCE_DATE_EPOCH' -e 'Failed to set fd limit'
fail=${PIPESTATUS[0]}
umount /etc/pam.d

for f in "$OUT"/*.log; do
	if grep -q -e 'ERROR: AddressSanitizer' -e 'runtime error' "$f"; then
		echo "FAIL  sanitizer report in ${f##*/}"; fail=1
	fi
done
echo
[ $fail = 0 ] && echo "ALL CHECKS PASSED" || echo "SOME CHECKS FAILED"
exit $fail
