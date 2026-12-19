#!/bin/sh
URL="${1:-https://www.youtube.com}"
export LANG=ru_RU.UTF-8
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
unset PULSE_SERVER 2>/dev/null || true
export LIBVA_DRIVER_NAME=i965

[ -r /var/lib/kos27/display.conf ] && /usr/local/bin/kos27-display.sh apply-xrandr >/dev/null 2>&1 || true
setxkbmap -layout us,ru -option grp:alt_shift_toggle 2>/dev/null || true
xsetroot -solid "#102438" 2>/dev/null || true
openbox >/dev/null 2>&1 &
WM_PID=$!

GPU_FLAGS="--disable-gpu"
if [ -e /dev/dri/card0 ] && ! grep -qw nomodeset /proc/cmdline 2>/dev/null; then
    GPU_FLAGS="--ignore-gpu-blocklist --enable-gpu-rasterization --enable-features=VaapiVideoDecoder,VaapiIgnoreDriverChecks --disable-features=UseChromeOSDirectVideoDecoder --renderer-process-limit=4"
fi

mkdir -p /tmp/kos27_chrome_cache /var/lib/kos27/browser_profile /var/lib/kos27/drive_c/Zagruzki
if id -u kosuser >/dev/null 2>&1; then
    chmod 666 /dev/dri/card* /dev/dri/renderD* 2>/dev/null || true
    chmod 755 /var/lib/kos27 /var/lib/kos27/drive_c 2>/dev/null || true
    chgrp kosuser /var/lib/kos27/drive_c/Zagruzki 2>/dev/null || true
    chmod 2775 /var/lib/kos27/drive_c/Zagruzki 2>/dev/null || true
    [ "$(stat -c '%U' /tmp/kos27_chrome_cache 2>/dev/null)" = "kosuser" ] || chown -R kosuser:kosuser /tmp/kos27_chrome_cache 2>/dev/null || true
    [ "$(stat -c '%U' /var/lib/kos27/browser_profile 2>/dev/null)" = "kosuser" ] || chown -R kosuser:kosuser /var/lib/kos27/browser_profile 2>/dev/null || true
    xhost +SI:localuser:kosuser >/dev/null 2>&1 || true
    PS_ENV=""
    [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ] && PS_ENV="PULSE_SERVER=tcp:127.0.0.1"
    su -s /bin/sh kosuser -c '
        export DISPLAY="$1" LANG=ru_RU.UTF-8 LIBVA_DRIVER_NAME=i965 MESA_GLTHREAD=true
        [ -n "$2" ] && export "$2"
        shift 2
        exec chromium "$@"
    ' -- _ "${DISPLAY:-:0}" "${PS_ENV}" \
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
else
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
fi

kill "${WM_PID}" 2>/dev/null || true
