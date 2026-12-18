#!/bin/sh
# Launches Steam (with Proton / Half-Life 2 / 3D OpenGL & Vulkan) as non-root user `kosuser` and returns to KOS27.
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
if [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ]; then export PULSE_SERVER=tcp:127.0.0.1; else unset PULSE_SERVER; fi
/usr/local/bin/kos27-xorg-prep.sh 2>/dev/null || true
chmod 666 /dev/dri/card* /dev/dri/renderD* 2>/dev/null || true

cat > /tmp/kos27_steam_session.sh << 'EOF'
#!/bin/sh
setxkbmap -layout us,ru -option grp:alt_shift_toggle 2>/dev/null || true
xsetroot -solid "#0e141b" 2>/dev/null || true
/usr/local/bin/kos27-display.sh apply-xrandr >/dev/null 2>&1 || true
openbox >/dev/null 2>&1 &
WM_PID=$!

xhost +SI:localuser:kosuser >/dev/null 2>&1 || true
PS_ENV=""; [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ] && PS_ENV="PULSE_SERVER=tcp:127.0.0.1 "
su - kosuser -c "DISPLAY=:0 ${PS_ENV}LANG=ru_RU.UTF-8 /usr/games/steam" >/var/log/kos27-steam.log 2>&1 || true

kill "${WM_PID}" 2>/dev/null || true
EOF
chmod +x /tmp/kos27_steam_session.sh

xinit /tmp/kos27_steam_session.sh -- :0 vt1 -nolisten tcp -keeptty >/dev/null 2>&1 || true
rm -f /tmp/kos27_steam_session.sh
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
