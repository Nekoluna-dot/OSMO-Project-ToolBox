#!/bin/sh
# tasks.sh — process snapshot for the desktop's 任务管理器 page.
# Output:
#   #info|<summary>
#   <pid>|<name>|<cpu%>|<rss_kb>|<killable>
#   #end
# CPU% is measured over a short interval (delta of utime+stime against the
# total jiffies delta), normalised so that one fully busy core reads 100%.

INTERVAL=0.4

snap() {
  awk '
    {
      sub(/.*\) /, "");                 # drop "pid (comm) "
      split($0, f, " ");
      n = split(FILENAME, a, "/");
      print a[3], f[12] + f[13], f[22]; # utime+stime, rss
    }
  ' /proc/[0-9]*/stat 2>/dev/null
}

cpu_total() { awk '/^cpu /{t=0; for(i=2;i<=NF;i++) t+=$i; print t}' /proc/stat; }

t0=$(cpu_total)
snap > /tmp/.tk0
sleep $INTERVAL
t1=$(cpu_total)
snap > /tmp/.tk1

nc=$(grep -c ^processor /proc/cpuinfo)
[ "$nc" -gt 0 ] || nc=1
load=$(cut -d' ' -f1-3 /proc/loadavg)
mem=$(awk '/MemTotal/{t=$2} /MemAvailable/{a=$2} END{printf "%.0f%%", (t-a)*100/t}' /proc/meminfo)
nproc=$(ls /proc | grep -c '^[0-9]')
echo "#info|$nproc 个进程 · 负载 $load · 内存 $mem"

awk -v t0="$t0" -v t1="$t1" -v nc="$nc" '
  NR == FNR { c0[$1] = $2; rss[$1] = $3; next }
  { c1[$1] = $2 }
  END {
    dt = t1 - t0;
    if (dt <= 0) dt = 1;
    for (pid in c1) {
      d = c1[pid] - c0[pid];
      if (d < 0) d = 0;
      nm = "";
      f = "/proc/" pid "/comm";
      getline nm < f;
      close(f);                         # else busybox awk keeps every file open
      gsub(/\n/, "", nm);
      if (nm == "") continue;
      # an empty cmdline means a kernel thread: show it, never offer to kill it
      f = "/proc/" pid "/cmdline";
      has_cmd = (getline cl < f);
      close(f);
      kill = 1;
      if (pid == 1 || !has_cmd) kill = 0;
      else if (nm ~ /^(systemd|kworker|kthreadd|ksoftirqd|migration|rcu|watchdog|idle)/) kill = 0;
      else if (nm ~ /^(weston|lvgl-ui|osk|wayland-seat-proxy|chrome)/) kill = 0;
      printf "%s|%s|%.1f|%d|%d\n", pid, nm, d * nc * 100 / dt, rss[pid], kill;
    }
  }
' /tmp/.tk0 /tmp/.tk1 | sort -t'|' -k3 -rn | head -40

rm -f /tmp/.tk0 /tmp/.tk1
echo "#end"
