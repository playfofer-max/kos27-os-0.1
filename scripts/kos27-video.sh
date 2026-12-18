#!/bin/sh
# Smooth fullscreen GPU-accelerated video playback via mpv on HDMI/VGA/Laptop (Esc / Q to return to KOS27!)
FILE="${1:-}"
[ -f "${FILE}" ] || exit 0
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
if [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ]; then export PULSE_SERVER=tcp:127.0.0.1; else unset PULSE_SERVER; fi
export LIBVA_DRIVER_NAME=i965
/usr/local/bin/kos27-xorg-prep.sh 2>/dev/null || true

cat > /tmp/kos27_mpv_session.sh << 'EOF'
#!/bin/sh
TARGET="$1"
if [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ]; then export PULSE_SERVER=tcp:127.0.0.1; else unset PULSE_SERVER; fi
export LIBVA_DRIVER_NAME=i965
/usr/local/bin/kos27-display.sh apply-xrandr >/dev/null 2>&1 || true
xsetroot -solid "#000000" 2>/dev/null || true
openbox >/dev/null 2>&1 &
WM_PID=$!
if [ -e /dev/dri/card0 ] && ! grep -qw nomodeset /proc/cmdline 2>/dev/null; then
    /usr/bin/mpv --fs --vo=gpu --hwdec=auto-safe --really-quiet "${TARGET}" >/dev/null 2>&1 || true
else
    /usr/bin/mpv --fs --vo=x11 --really-quiet "${TARGET}" >/dev/null 2>&1 || true
fi
kill "${WM_PID}" 2>/dev/null || true
EOF
chmod +x /tmp/kos27_mpv_session.sh

xinit /tmp/kos27_mpv_session.sh "${FILE}" -- :0 vt1 -nolisten tcp -keeptty >/dev/null 2>&1 || true
rm -f /tmp/kos27_mpv_session.sh
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
