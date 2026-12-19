#!/bin/sh
# Smooth fullscreen GPU-accelerated video playback via mpv on HDMI/VGA/Laptop (Esc / Q to return to KOS27!)
FILE="${1:-}"
[ -f "${FILE}" ] || exit 0
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
unset PULSE_SERVER 2>/dev/null || true
export LIBVA_DRIVER_NAME=i965
/usr/local/bin/kos27-xorg-prep.sh 2>/dev/null || true

SESS=$(mktemp /tmp/kos27_mpv_XXXXXX.sh)
trap 'rm -f "${SESS}" 2>/dev/null || true' EXIT
cat > "${SESS}" << 'EOF'
#!/bin/sh
TARGET="$1"
unset PULSE_SERVER 2>/dev/null || true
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
chmod +x "${SESS}"

xinit "${SESS}" "${FILE}" -- :0 vt1 -nolisten tcp -keeptty >/dev/null 2>&1 || true
rm -f "${SESS}"
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
