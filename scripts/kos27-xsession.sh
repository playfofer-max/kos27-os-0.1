#!/bin/sh
URL="${1:-https://www.youtube.com}"
export LANG=ru_RU.UTF-8

setxkbmap -layout us,ru -option grp:alt_shift_toggle 2>/dev/null || true
xsetroot -solid "#102438" 2>/dev/null || true
openbox >/dev/null 2>&1 &
WM_PID=$!

chromium \
  --no-sandbox \
  --disable-gpu-sandbox \
  --no-first-run \
  --disable-infobars \
  --disable-session-crashed-bubble \
  --start-maximized \
  --lang=ru \
  --user-data-dir=/var/lib/kos27/browser_profile \
  "${URL}" >/dev/null 2>&1

kill "${WM_PID}" 2>/dev/null || true
