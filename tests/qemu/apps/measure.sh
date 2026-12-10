#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Runs inside the guest (from the test USB stick), as the live user, while the
# desktop session runs on tty1. Starts one program through the compositor, so
# it lands in its own systemd scope in app.slice exactly as when launched from
# the lens, and reports what it costs.
#
#   measure.sh start NAME SETTLE_S COMMAND...   -> one "app=..." line
#   measure.sh stop NAME
set -u
uid=$(id -u)
export XDG_RUNTIME_DIR=/run/user/$uid WAYLAND_DISPLAY=wayland-0
SL=/sys/fs/cgroup/user.slice/user-$uid.slice/user@$uid.service/app.slice
avail() { awk '/^MemAvailable:/ {print $2}' /proc/meminfo; }
windows() { strata-ctl state 2>/dev/null | grep -c 'id='; }
cpu_usec() { awk '/^usage_usec/ {print $2}' "$SL/$1/cpu.stat" 2>/dev/null || echo 0; }

case ${1:-} in
start)
	name=$2 settle=$3
	shift 3
	ls "$SL" > "/tmp/scopes.$name"
	w0=$(windows)
	before=$(avail)
	t0=$(date +%s%N)
	strata-ctl exec "$*"
	# The first window shows the program is up; then let it settle (load
	# pages, build caches) before measuring.
	t_win=-1
	i=0
	while [ $i -lt "$settle" ]; do
		if [ "$t_win" = -1 ] && [ "$(windows)" -gt "$w0" ]; then
			t_win=$(( ($(date +%s%N) - t0) / 1000000 ))
			break
		fi
		sleep 1
		i=$((i + 1))
	done
	[ "$t_win" = -1 ] || sleep "$((settle / 3 + 5))"
	scope=$(ls "$SL" | grep -vxF -f "/tmp/scopes.$name" | grep '\.scope$' | head -n 1)
	cur=0 peak=0 pss=0 n=0 cpu=0
	if [ -n "$scope" ]; then
		cur=$(cat "$SL/$scope/memory.current" 2>/dev/null || echo 0)
		peak=$(cat "$SL/$scope/memory.peak" 2>/dev/null || echo 0)
		for p in $(cat "$SL/$scope/cgroup.procs"); do
			v=$(awk '/^Pss:/ {print $2}' "/proc/$p/smaps_rollup" 2>/dev/null)
			pss=$((pss + ${v:-0}))
			n=$((n + 1))
		done
		c0=$(cpu_usec "$scope")
		sleep 10
		c1=$(cpu_usec "$scope")
		cpu=$(( (c1 - c0) / 1000 ))
	fi
	after=$(avail)
	echo "$scope" > "/tmp/scope.$name"
	echo "app=$name window_ms=$t_win avail_delta_kb=$((before - after)) cgroup_kb=$((cur / 1024))" \
	     "peak_kb=$((peak / 1024)) pss_kb=$pss procs=$n cpu_ms_per_10s=$cpu windows=$(windows) scope=${scope:-none}"
	;;
stop)
	scope=$(cat "/tmp/scope.$2" 2>/dev/null)
	[ -n "$scope" ] && systemctl --user stop "$scope" 2>/dev/null
	# Give memory back before the next program is measured.
	sleep 4
	;;
*)
	sed -n '3,10p' "$0"
	exit 2
	;;
esac
