#!/bin/sh
# Runs Chromium with Intel HD 5500 3D/VA-API hardware acceleration and returns straight to KOS27.
URL="${1:-https://www.youtube.com}"
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
if [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ]; then export PULSE_SERVER=tcp:127.0.0.1; else unset PULSE_SERVER; fi
mkdir -p "${XDG_RUNTIME_DIR}" /var/lib/kos27/browser_profile
/usr/local/bin/kos27-xorg-prep.sh 2>/dev/null || true

xinit /usr/local/bin/kos27-xsession.sh "${URL}" -- :0 vt1 -nolisten tcp -keeptty >/dev/null 2>&1 || true

printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
