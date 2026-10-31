#!/bin/sh
export XDG_RUNTIME_DIR=/run/user/root
export WAYLAND_DISPLAY=wayland-1
export LD_LIBRARY_PATH=/usr/lib:/usr/lib/aarch64-linux-gnu
nohup weston --debug --use-pixman --idle-time=0 --log=/tmp/logcat.weston.log --config=/etc/xdg/weston/weston.ini >/tmp/weston.out 2>&1 &
echo "started pid=$!"
sleep 6
ps -A -o PID,NAME,ARGS | grep weston | grep -v grep
