#!/bin/sh
# Launches Windows .exe / .msi applications via Wine with 3D acceleration and returns cleanly to KOS27!
FILE="${1:-}"
[ -f "${FILE}" ] || exit 0
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
if [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ]; then export PULSE_SERVER=tcp:127.0.0.1; else unset PULSE_SERVER; fi
export WINEPREFIX=/var/lib/kos27/wine_c
export WINEDEBUG=-all
export LANG=ru_RU.UTF-8
mkdir -p "${WINEPREFIX}"
/usr/local/bin/kos27-xorg-prep.sh 2>/dev/null || true

cat > /tmp/kos27_wine_session.sh << 'EOF'
#!/bin/sh
TARGET="$1"
export WINEPREFIX=/var/lib/kos27/wine_c
export WINEDEBUG=-all
if [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ]; then export PULSE_SERVER=tcp:127.0.0.1; else unset PULSE_SERVER; fi
setxkbmap -layout us,ru -option grp:alt_shift_toggle 2>/dev/null || true
xsetroot -solid "#102438" 2>/dev/null || true
/usr/local/bin/kos27-display.sh apply-xrandr >/dev/null 2>&1 || true
openbox >/dev/null 2>&1 &
WM_PID=$!

DIR=$(dirname "${TARGET}")
cd "${DIR}" 2>/dev/null || true
case "${TARGET}" in
    *.msi|*.MSI) wine msiexec /i "${TARGET}" >/var/log/kos27-wine.log 2>&1 || true ;;
    *)           wine "${TARGET}" >/var/log/kos27-wine.log 2>&1 || true ;;
esac
wineserver -w >/dev/null 2>&1 || true

kill "${WM_PID}" 2>/dev/null || true
EOF
chmod +x /tmp/kos27_wine_session.sh

xinit /tmp/kos27_wine_session.sh "${FILE}" -- :0 vt1 -nolisten tcp -keeptty >/dev/null 2>&1 || true
rm -f /tmp/kos27_wine_session.sh
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
