#!/bin/sh
# Launches hardware-accelerated 3D OpenGL test (glxgears) on Intel HD 5500 and returns to KOS27 on Esc / close.
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
/usr/local/bin/kos27-xorg-prep.sh 2>/dev/null || true

SESS=$(mktemp /tmp/kos27_3d_XXXXXX.sh)
trap 'rm -f "${SESS}" 2>/dev/null || true' EXIT
cat > "${SESS}" << 'EOF'
#!/bin/sh
xsetroot -solid "#0b1a2d" 2>/dev/null || true
/usr/local/bin/kos27-display.sh apply-xrandr >/dev/null 2>&1 || true
openbox >/dev/null 2>&1 &
WM_PID=$!
glxinfo -B > /var/log/kos27-3d.log 2>&1 || true
vulkaninfo --summary >> /var/log/kos27-3d.log 2>&1 || true
glxgears -geometry 900x620 >/dev/null 2>&1 || true
kill "${WM_PID}" 2>/dev/null || true
EOF
chmod +x "${SESS}"

xinit "${SESS}" -- :0 vt1 -nolisten tcp -keeptty >/dev/null 2>&1 || true
rm -f "${SESS}"
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
