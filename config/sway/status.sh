#!/bin/sh
prev_total=0; prev_idle=0
while true; do
  read -r _ u n sys idle iow irq sirq _ < /proc/stat
  total=$((u+n+sys+idle+iow+irq+sirq))
  diff_total=$((total - prev_total))
  diff_idle=$((idle - prev_idle))
  cpu=$(( diff_total > 0 ? (100 * (diff_total - diff_idle)) / diff_total : 0 ))
  prev_total=$total; prev_idle=$idle

  ram=$(awk '/MemTotal:/ {t=$2} /MemAvailable:/ {a=$2} END {printf "%.1f/%.1fG", (t-a)/1048576, t/1048576}' /proc/meminfo)

  gpu=$(cat /sys/class/drm/card*/device/gpu_busy_percent 2>/dev/null | head -1)
  if [ -n "$gpu" ]; then
    gpu_str="${gpu}%"
  else
    mhz=$(cat /sys/class/drm/card*/gt_cur_freq_mhz 2>/dev/null | head -1)
    [ -z "$mhz" ] && mhz=$(cat /sys/class/drm/card*/gt/gt0/rps_cur_freq_mhz 2>/dev/null | head -1)
    gpu_str="${mhz:+${mhz}MHz}"
  fi

  vol=$(pactl get-sink-volume @DEFAULT_SINK@ 2>/dev/null | grep -o "[0-9]\+%" | head -1)
  echo "CPU: ${cpu}%  |  RAM: ${ram}  |  GPU: ${gpu_str:-N/A}  |  VOL: ${vol:-N/A}  |  $(date +'%a %b %d  %I:%M %p')"
  sleep 1
done
