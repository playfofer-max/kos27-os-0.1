#!/bin/sh
URL="${1:-https://www.youtube.com}"
export LANG=ru_RU.UTF-8
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
if [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ]; then export PULSE_SERVER=tcp:127.0.0.1; else unset PULSE_SERVER; fi
export LIBVA_DRIVER_NAME=i965

/usr/local/bin/kos27-display.sh apply-xrandr >/dev/null 2>&1 || true
setxkbmap -layout us,ru -option grp:alt_shift_toggle 2>/dev/null || true
xsetroot -solid "#102438" 2>/dev/null || true
openbox >/dev/null 2>&1 &
WM_PID=$!

GPU_FLAGS="--disable-gpu"
if [ -e /dev/dri/card0 ] && ! grep -qw nomodeset /proc/cmdline 2>/dev/null; then
    GPU_FLAGS="--ignore-gpu-blocklist --enable-gpu-rasterization --enable-zero-copy --enable-features=VaapiVideoDecoder,VaapiIgnoreDriverChecks --renderer-process-limit=4"
fi

mkdir -p /tmp/kos27_chrome_cache
chromium \
  --no-sandbox \
  --disable-gpu-sandbox \
  ${GPU_FLAGS} \
  --no-first-run \
  --no-default-browser-check \
  --disable-background-networking \
  --disable-sync \
  --disable-infobars \
  --disable-session-crashed-bubble \
  --disk-cache-dir=/tmp/kos27_chrome_cache \
  --disk-cache-size=134217728 \
  --start-maximized \
  --lang=ru \
  --user-data-dir=/var/lib/kos27/browser_profile \
  "${URL}" >/dev/null 2>&1

kill "${WM_PID}" 2>/dev/null || true
