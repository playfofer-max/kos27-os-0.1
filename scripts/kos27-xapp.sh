#!/bin/sh
# Launches windowed X11 apps (Chromium, 3D OpenGL, mpv, Wine, Java, Steam) directly on top of live KOS27!
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export DISPLAY="${DISPLAY:-:0}"
export LANG=ru_RU.UTF-8
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
export LIBVA_DRIVER_NAME=i965
export MESA_GLTHREAD=true
unset PULSE_SERVER 2>/dev/null || true

KIND="${1:-}"
ARG="${2:-}"

SCR_W=1366; SCR_H=768
if command -v xrandr >/dev/null 2>&1; then
    XR_OUT=$(xrandr --current 2>/dev/null || true)
    RES=$(printf '%s
' "${XR_OUT}" | awk '/current [0-9]+ x [0-9]+/{for(i=1;i<=NF;i++) if($i=="current"){gsub(/,/,"",$(i+3)); print $(i+1)"x"$(i+3); exit}}')
    [ -n "${RES}" ] || RES=$(printf '%s
' "${XR_OUT}" | awk '/\*/{print $1; exit}')
    if [ -n "${RES}" ]; then
        CW=$(echo "${RES}" | cut -dx -f1); CH=$(echo "${RES}" | cut -dx -f2)
        [ "${CW}" -ge 640 ] 2>/dev/null && SCR_W="${CW}"
        [ "${CH}" -ge 480 ] 2>/dev/null && SCR_H="${CH}"
    fi
fi
BW=980; BH=620; BX=220; BY=34
[ "${BW}" -gt "$((SCR_W - 60))" ] && BW=$((SCR_W - 60))
[ "${BH}" -gt "$((SCR_H - 90))" ] && BH=$((SCR_H - 90))
[ "$((BX + BW))" -gt "${SCR_W}" ] && BX=$(( (SCR_W - BW) / 2 ))
[ "${BX}" -lt 8 ] && BX=8

MW=820; MH=480; MX=160; MY=60
[ "${MW}" -gt "$((SCR_W - 40))" ] && MW=$((SCR_W - 40))
[ "${MH}" -gt "$((SCR_H - 100))" ] && MH=$((SCR_H - 100))
[ "$((MX + MW))" -gt "${SCR_W}" ] && MX=$(( (SCR_W - MW) / 2 ))
[ "${MX}" -lt 8 ] && MX=8

GX=$(( (SCR_W - 540) / 2 )); GY=$(( (SCR_H - 432) / 2 ))
[ "${GX}" -lt 8 ] && GX=8; [ "${GY}" -lt 8 ] && GY=8

MEM_MB=$(awk '/^MemTotal:/{print int($2/1024); exit}' /proc/meminfo 2>/dev/null || echo 2048)
JMAX=$((MEM_MB / 2))
[ "${JMAX}" -lt 512 ] && JMAX=512
[ "${JMAX}" -gt 4096 ] && JMAX=4096

case "${KIND}" in
    browser)
        URL="${ARG:-https://ya.ru}"
        GPU_FLAGS="--disable-gpu"
        if [ -e /dev/dri/card0 ] && ! grep -qw nomodeset /proc/cmdline 2>/dev/null; then
            GPU_FLAGS="--ignore-gpu-blocklist --enable-gpu-rasterization --enable-features=VaapiVideoDecoder,VaapiIgnoreDriverChecks --disable-features=UseChromeOSDirectVideoDecoder --renderer-process-limit=4"
        fi
        mkdir -p /tmp/kos27_chrome_cache /var/lib/kos27/browser_profile /var/lib/kos27/drive_c/Zagruzki
        # Security v20.0: Run Chromium as non-root `kosuser` with REAL sandbox (no --no-sandbox!)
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
            exec su -s /bin/sh kosuser -c '
                export DISPLAY="$1" LANG=ru_RU.UTF-8 LIBVA_DRIVER_NAME=i965 MESA_GLTHREAD=true
                [ -n "$2" ] && export "$2"
                shift 2
                exec chromium "$@"
            ' -- _ "${DISPLAY}" "${PS_ENV}" \
                ${GPU_FLAGS} \
                --no-first-run \
                --no-default-browser-check \
                --disable-background-networking \
                --disable-sync \
                --disable-infobars \
                --disable-session-crashed-bubble \
                --disk-cache-dir=/tmp/kos27_chrome_cache \
                --disk-cache-size=134217728 \
                --window-size="${BW},${BH}" \
                --window-position="${BX},${BY}" \
                --lang=ru \
                --user-data-dir=/var/lib/kos27/browser_profile \
                "${URL}" >/var/log/kos27-browser.log 2>&1
        fi
        exec chromium \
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
            --window-size="${BW},${BH}" \
            --window-position="${BX},${BY}" \
            --lang=ru \
            --user-data-dir=/var/lib/kos27/browser_profile \
            "${URL}" >/var/log/kos27-browser.log 2>&1
        ;;
    app)
        # Safe launcher for user-installed apps from KOS27 Software Store (runs non-root under kosuser!)
        APP_BIN="${ARG}"
        printf '%s' "${APP_BIN}" | grep -Eq '^[a-zA-Z0-9._-]+$' || exit 1
        command -v "${APP_BIN}" >/dev/null 2>&1 || exit 1
        if id -u kosuser >/dev/null 2>&1; then
            chmod 666 /dev/dri/card* /dev/dri/renderD* 2>/dev/null || true
            xhost +SI:localuser:kosuser >/dev/null 2>&1 || true
            PS_ENV=""
            [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ] && PS_ENV="PULSE_SERVER=tcp:127.0.0.1"
            exec su -s /bin/sh kosuser -c '
                export DISPLAY="$1" LANG=ru_RU.UTF-8 MESA_GLTHREAD=true
                [ -n "$2" ] && export "$2"
                exec "$3"
            ' -- _ "${DISPLAY}" "${PS_ENV}" "${APP_BIN}" >/var/log/kos27-app.log 2>&1
        fi
        exec "${APP_BIN}" >/var/log/kos27-app.log 2>&1
        ;;
    3dtest)
        glxinfo -B > /var/log/kos27-3d.log 2>&1 || true
        vulkaninfo --summary >> /var/log/kos27-3d.log 2>&1 || true
        # Hardware-accelerated OpenGL 3D window right over live KOS27 desktop!
        exec glxgears -geometry "540x400+${GX}+${GY}" >/dev/null 2>&1
        ;;
    video)
        [ -f "${ARG}" ] || exit 0
        if [ -e /dev/dri/card0 ] && ! grep -qw nomodeset /proc/cmdline 2>/dev/null; then
            exec /usr/bin/mpv --vo=gpu --hwdec=vaapi-copy,auto-safe --geometry="${MW}x${MH}+${MX}+${MY}" --title="KOS27 Video" "${ARG}" >/dev/null 2>&1
        else
            exec /usr/bin/mpv --vo=x11 --geometry="${MW}x${MH}+${MX}+${MY}" --title="KOS27 Video" "${ARG}" >/dev/null 2>&1
        fi
        ;;
    wine)
        [ -f "${ARG}" ] || exit 0
        export WINEPREFIX=/var/lib/kos27/wine_c
        export WINEDEBUG=-all
        mkdir -p "${WINEPREFIX}"
        cd "$(dirname "${ARG}")" 2>/dev/null || true
        case "${ARG}" in
            *.msi|*.MSI) exec wine msiexec /i "${ARG}" >/var/log/kos27-wine.log 2>&1 ;;
            *)           exec wine "${ARG}" >/var/log/kos27-wine.log 2>&1 ;;
        esac
        ;;
    java)
        [ -f "${ARG}" ] || exit 0
        export _JAVA_AWT_WM_NONREPARENTING=1
        cd "$(dirname "${ARG}")" 2>/dev/null || true
        exec java -Xms256M -Xmx"${JMAX}M" -jar "${ARG}" >/var/log/kos27-java.log 2>&1
        ;;
    steam)
        chmod 666 /dev/dri/card* /dev/dri/renderD* 2>/dev/null || true
        xhost +SI:localuser:kosuser >/dev/null 2>&1 || true
        PS_ENV=""
        [ "$(cat /tmp/kos27_audio_backend 2>/dev/null)" = "pulse" ] && PS_ENV="PULSE_SERVER=tcp:127.0.0.1 "
        if [ ! -x /usr/games/steam ]; then echo "Steam не установлен в образе" > /var/log/kos27-steam.log; exit 1; fi
        exec su - kosuser -c "DISPLAY=${DISPLAY} ${PS_ENV}MESA_GLTHREAD=true LANG=ru_RU.UTF-8 /usr/games/steam" >/var/log/kos27-steam.log 2>&1
        ;;
    happ)
        modprobe tun 2>/dev/null || true
        if command -v systemctl >/dev/null 2>&1; then
            systemctl start happd >/dev/null 2>&1 || true
        fi
        export QT_QPA_PLATFORM=xcb
        export QT_AUTO_SCREEN_SCALE_FACTOR=0
        export QTWEBENGINE_DISABLE_SANDBOX=1
        HAPP_BIN=""
        for cand in /usr/local/bin/happ-desktop-bin /usr/bin/Happ /usr/bin/happ /opt/happ/Happ /opt/happ/happ /opt/Happ/Happ /opt/happ/bin/Happ /opt/happ/bin/happ; do
            if [ -x "${cand}" ]; then
                HAPP_BIN="${cand}"
                break
            fi
        done
        if [ -z "${HAPP_BIN}" ]; then
            for df in /usr/share/applications/*happ*.desktop /usr/share/applications/*Happ*.desktop; do
                [ -r "${df}" ] || continue
                EX=$(awk -F= '/^Exec=/{print $2; exit}' "${df}" | awk '{print $1}' | tr -d '"')
                if [ -n "${EX}" ] && [ -x "${EX}" ]; then
                    HAPP_BIN="${EX}"
                    break
                fi
            done
        fi
        if [ -z "${HAPP_BIN}" ]; then
            echo "Happ Desktop не найден в образе (проверьте сборку Happ.linux.x64.deb)" > /var/log/kos27-happ.log
            exit 1
        fi
        exec "${HAPP_BIN}" >/var/log/kos27-happ.log 2>&1
        ;;
esac
