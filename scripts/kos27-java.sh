#!/bin/sh
# Launches Java .jar applications (e.g. TLauncher.jar for Minecraft) with Intel HD 5500 3D OpenGL!
FILE="${1:-}"
[ -f "${FILE}" ] || exit 0
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
if [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ]; then export PULSE_SERVER=tcp:127.0.0.1; else unset PULSE_SERVER; fi
export LANG=ru_RU.UTF-8
/usr/local/bin/kos27-xorg-prep.sh 2>/dev/null || true

cat > /tmp/kos27_java_session.sh << 'EOF'
#!/bin/sh
TARGET="$1"
export HOME=/var/lib/kos27
if [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ]; then export PULSE_SERVER=tcp:127.0.0.1; else unset PULSE_SERVER; fi
export _JAVA_AWT_WM_NONREPARENTING=1
setxkbmap -layout us,ru -option grp:alt_shift_toggle 2>/dev/null || true
xsetroot -solid "#102438" 2>/dev/null || true
/usr/local/bin/kos27-display.sh apply-xrandr >/dev/null 2>&1 || true
openbox >/dev/null 2>&1 &
WM_PID=$!

DIR=$(dirname "${TARGET}")
cd "${DIR}" 2>/dev/null || true
MEM_MB=$(awk '/^MemTotal:/{print int($2/1024); exit}' /proc/meminfo 2>/dev/null || echo 2048); JMAX=$((MEM_MB / 2)); [ "${JMAX}" -lt 512 ] && JMAX=512; [ "${JMAX}" -gt 4096 ] && JMAX=4096
java -Xms256M -Xmx"${JMAX}M" -jar "${TARGET}" >/var/log/kos27-java.log 2>&1 || true

kill "${WM_PID}" 2>/dev/null || true
EOF
chmod +x /tmp/kos27_java_session.sh

xinit /tmp/kos27_java_session.sh "${FILE}" -- :0 vt1 -nolisten tcp -keeptty >/dev/null 2>&1 || true
rm -f /tmp/kos27_java_session.sh
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
