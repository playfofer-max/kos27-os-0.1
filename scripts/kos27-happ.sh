#!/bin/sh
# Runs official Happ Desktop (Qt6 + Xray-core) in an X11 window when KOS27 is in /dev/fb0 fallback mode.
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
unset PULSE_SERVER 2>/dev/null || true
mkdir -p "${XDG_RUNTIME_DIR}"
/usr/local/bin/kos27-xorg-prep.sh 2>/dev/null || true

SESS=$(mktemp /tmp/kos27_happ_sess_XXXXXX.sh)
trap 'rm -f "${SESS}" 2>/dev/null || true' EXIT
cat > "${SESS}" << 'EOF'
#!/bin/sh
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export DISPLAY="${DISPLAY:-:0}"
export LANG=ru_RU.UTF-8
/usr/local/bin/kos27-display.sh apply-xrandr >/dev/null 2>&1 || true
setxkbmap -layout us,ru -option grp:alt_shift_toggle 2>/dev/null || true
openbox >/dev/null 2>&1 &
WM_PID=$!
sleep 0.3
/usr/local/bin/kos27-xapp.sh happ
kill "${WM_PID}" 2>/dev/null || true
EOF
chmod +x "${SESS}"
xinit "${SESS}" -- :0 vt1 -nolisten tcp -keeptty >/dev/null 2>&1 || true
rm -f "${SESS}"
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
