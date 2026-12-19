#!/bin/sh
# KOS27 v20.5 Automatic System Diagnostics & Auto-Fix Tool
# Usage:
#   kos27-check.sh               - Pretty terminal report
#   kos27-check.sh --pipe        - Machine-readable STATUS|CODE|TITLE|DETAIL lines (for GUI)
#   kos27-check.sh --fix         - Automatically repair common issues, then print report
#   kos27-check.sh --save [file] - Save full Russian text report to C:\Diag_Report.txt
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
# Root connects directly to local PulseAudio UNIX socket (avoids false TCP failures!)
unset PULSE_SERVER 2>/dev/null || true

MODE="pretty"
SAVE_PATH="/var/lib/kos27/drive_c/Diag_Report.txt"
DO_FIX=0

while [ $# -gt 0 ]; do
    case "$1" in
        --pipe) MODE="pipe" ;;
        --fix)  DO_FIX=1 ;;
        --save)
            MODE="save"
            if [ -n "${2:-}" ] && [ "${2#-}" = "$2" ]; then
                SAVE_PATH="$2"
                shift
            fi
            ;;
        --help|-h)
            echo "KOS27 System Check v20.5: kos27-check.sh [--pipe] [--fix] [--save [path]]"
            exit 0
            ;;
    esac
    shift
done

FIX_LOG=""
add_fix() {
    if [ -z "${FIX_LOG}" ]; then FIX_LOG="$1"; else FIX_LOG="${FIX_LOG}; $1"; fi
}

if [ "${DO_FIX}" -eq 1 ]; then
    # 1. Ensure user directories exist
    mkdir -p /var/lib/kos27/drive_c/Zagruzki /var/lib/kos27/trash /var/lib/kos27/browser_profile /tmp/runtime-kos27 /var/log 2>/dev/null || true
    chmod 700 /tmp/runtime-kos27 2>/dev/null || true
    add_fix "dirs"

    # 2. Load missing hardware modules
    for mod in tun uvcvideo snd_hda_intel snd_hda_codec_realtek; do
        if [ -w /proc/modules ] || [ "$(id -u)" -eq 0 ]; then
            modprobe "${mod}" >/dev/null 2>&1 || true
        fi
    done

    # 3. Unblock wireless radios
    if command -v rfkill >/dev/null 2>&1; then
        rfkill unblock wifi >/dev/null 2>&1 || true
        rfkill unblock bluetooth >/dev/null 2>&1 || true
        add_fix "rfkill"
    fi

    # 4. Fix DRI 3D permissions & Xorg config
    if [ -e /dev/dri/card0 ] && [ "$(id -u)" -eq 0 ]; then
        chmod 666 /dev/dri/card* /dev/dri/renderD* 2>/dev/null || true
    fi
    if [ -x /usr/local/bin/kos27-xorg-prep.sh ] && [ "$(id -u)" -eq 0 ]; then
        /usr/local/bin/kos27-xorg-prep.sh >/dev/null 2>&1 || true
        add_fix "xorg-3d"
    fi

    # 5. Restart/repair audio if missing ready flag, muted, or trapped on auto_null
    NEED_AUD_FIX=0
    [ ! -f /tmp/kos27_audio_ready ] && NEED_AUD_FIX=1
    if command -v pactl >/dev/null 2>&1 && pactl info >/dev/null 2>&1; then
        DEFSINK=$(pactl get-default-sink 2>/dev/null || pactl info 2>/dev/null | awk -F': ' '/Default Sink:/{print $2; exit}')
        [ "${DEFSINK}" = "auto_null" ] && NEED_AUD_FIX=1
    fi
    if [ "${NEED_AUD_FIX}" -eq 1 ] && [ -x /usr/local/bin/kos27-audio-init.sh ] && [ "$(id -u)" -eq 0 ]; then
        /usr/local/bin/kos27-audio-init.sh >/var/log/kos27-audio.log 2>&1 || true
        add_fix "audio"
    elif [ -r /tmp/kos27_audio_card ] && command -v amixer >/dev/null 2>&1; then
        ACARD=$(cat /tmp/kos27_audio_card 2>/dev/null || echo "0")
        amixer -c "${ACARD}" -q sset Master unmute 85% >/dev/null 2>&1 || true
        amixer -c "${ACARD}" -q sset Speaker unmute 100% >/dev/null 2>&1 || true
        add_fix "unmute"
    fi

    # 6. Restart NetworkManager if systemd is active and NM failed
    if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ] && [ "$(id -u)" -eq 0 ]; then
        if ! systemctl is-active --quiet NetworkManager 2>/dev/null; then
            systemctl restart NetworkManager >/dev/null 2>&1 || true
            add_fix "NetworkManager"
        fi
    fi

    # 6b. Re-apply Seagate/SATA HDD tuning (BFQ + APM 254 + ALPM max_performance)
    if [ -x /usr/local/bin/kos27-hdd-tune.sh ] && [ "$(id -u)" -eq 0 ]; then
        /usr/local/bin/kos27-hdd-tune.sh >/var/log/kos27-hdd.log 2>&1 || true
        add_fix "hdd-tune"
    fi

    # 6c. Start CUPS if stopped & repair kosuser permissions for Chromium sandbox
    if [ "$(id -u)" -eq 0 ]; then
        if command -v systemctl >/dev/null 2>&1 && systemctl is-system-running >/dev/null 2>&1; then
            systemctl start cups.service >/dev/null 2>&1 && add_fix "cups" || true
        fi
        if id -u kosuser >/dev/null 2>&1; then
            mkdir -p /var/lib/kos27/drive_c/Zagruzki /var/lib/kos27/browser_profile
            chgrp kosuser /var/lib/kos27/drive_c/Zagruzki 2>/dev/null || true
            chmod 2775 /var/lib/kos27/drive_c/Zagruzki 2>/dev/null || true
            chown -R kosuser:kosuser /var/lib/kos27/browser_profile 2>/dev/null || true
            add_fix "sandbox-perms"
        fi
    fi

    # 7. Free stale RAM cache / temp conversion files safely
    rm -f /tmp/kos27_img_conv.bmp /tmp/kos27_doc_preview.txt 2>/dev/null || true
    if [ -w /proc/sys/vm/drop_caches ]; then
        sync 2>/dev/null || true
        echo 1 > /proc/sys/vm/drop_caches 2>/dev/null || true
        add_fix "cache"
    fi
fi

# Strip '|' and newlines from details so --pipe stays strictly 4 columns
clean_str() {
    printf '%s' "$1" | tr '|\r\n' '   ' | sed 's/  */ /g; s/^ //; s/ $//'
}

OK_CNT=0
WARN_CNT=0
FAIL_CNT=0
REPORT_BUF=""

emit() {
    st="$1"
    code="$2"
    title="$3"
    detail="$(clean_str "$4")"
    case "${st}" in
        OK)   OK_CNT=$((OK_CNT + 1)) ;;
        WARN) WARN_CNT=$((WARN_CNT + 1)) ;;
        FAIL) FAIL_CNT=$((FAIL_CNT + 1)) ;;
    esac
    if [ "${MODE}" = "pipe" ]; then
        printf '%s|%s|%s|%s\n' "${st}" "${code}" "${title}" "${detail}"
    elif [ "${MODE}" = "save" ]; then
        REPORT_BUF="${REPORT_BUF}[${st}] ${title}: ${detail}
"
    else
        printf '[%-4s] %-26s %s\n' "${st}" "${title}" "${detail}"
    fi
}

# 1. CPU & Temperature
CPU_MODEL=$(awk -F': ' '/^model name/{print $2; exit}' /proc/cpuinfo 2>/dev/null)
[ -n "${CPU_MODEL}" ] || CPU_MODEL="x86_64 CPU"
CORES=$(grep -c '^processor' /proc/cpuinfo 2>/dev/null || true)
[ -n "${CORES}" ] && [ "${CORES}" -gt 0 ] 2>/dev/null || CORES=1
GOV=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null || echo "n/a")
MHZ=""
if [ -r /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq ]; then
    KHZ=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2>/dev/null || echo 0)
    MHZ="$((KHZ / 1000)) MHz"
fi
TEMP_C=""
for tz in /sys/class/thermal/thermal_zone*; do
    [ -r "${tz}/type" ] && [ -r "${tz}/temp" ] || continue
    TY=$(cat "${tz}/type" 2>/dev/null || true)
    if [ "${TY}" = "x86_pkg_temp" ]; then
        RAW_T=$(cat "${tz}/temp" 2>/dev/null || echo 0)
        TEMP_C=$((RAW_T / 1000))
        break
    fi
done
if [ -z "${TEMP_C}" ] && [ -r /sys/class/thermal/thermal_zone0/temp ]; then
    RAW_T=$(cat "/sys/class/thermal/thermal_zone0/temp" 2>/dev/null || echo 0)
    if [ "${RAW_T}" -gt 1000 ] 2>/dev/null; then
        TEMP_C=$((RAW_T / 1000))
    else
        TEMP_C="${RAW_T}"
    fi
fi
CPU_DET="${CPU_MODEL} (${CORES} ядр., ${MHZ:-n/a}, ${GOV}${TEMP_C:+, ${TEMP_C}C})"
if [ -n "${TEMP_C}" ] && [ "${TEMP_C}" -ge 90 ] 2>/dev/null; then
    emit "FAIL" "CPU" "Процессор и температура" "Перегрев! ${CPU_DET}"
elif [ -n "${TEMP_C}" ] && [ "${TEMP_C}" -ge 78 ] 2>/dev/null; then
    emit "WARN" "CPU" "Процессор и температура" "Горячий: ${CPU_DET}"
else
    emit "OK" "CPU" "Процессор и температура" "${CPU_DET}"
fi

# 2. RAM & tmpfs
MEM_TOT_KB=$(awk '/^MemTotal:/{print $2; exit}' /proc/meminfo 2>/dev/null || echo 0)
MEM_AV_KB=$(awk '/^MemAvailable:/{print $2; exit}' /proc/meminfo 2>/dev/null || echo 0)
[ -n "${MEM_TOT_KB}" ] || MEM_TOT_KB=0
[ -n "${MEM_AV_KB}" ] || MEM_AV_KB=0
MEM_TOT_MB=$((MEM_TOT_KB / 1024))
MEM_AV_MB=$((MEM_AV_KB / 1024))
TMP_FS=$(awk '$2=="/tmp"{print $3; exit}' /proc/mounts 2>/dev/null || true)
LOG_FS=$(awk '$2=="/var/log"{print $3; exit}' /proc/mounts 2>/dev/null || true)
ZRAM_ST="нет"; grep -q zram0 /proc/swaps 2>/dev/null && ZRAM_ST="OK"
RAM_DET="${MEM_AV_MB} MB своб. из ${MEM_TOT_MB} MB (zram=${ZRAM_ST}, /tmp=${TMP_FS:-disk}, /var/log=${LOG_FS:-disk})"
if [ "${MEM_AV_MB}" -lt 150 ] 2>/dev/null; then
    emit "FAIL" "RAM" "Оперативная память" "Мало ОЗУ: ${RAM_DET}"
elif [ "${MEM_AV_MB}" -lt 512 ] 2>/dev/null; then
    emit "WARN" "RAM" "Оперативная память" "${RAM_DET}"
else
    emit "OK" "RAM" "Оперативная память" "${RAM_DET}"
fi

# 3. Root Disk C:
DF_LINE=$(df -Pm / 2>/dev/null | awk 'NR==2{print $2, $3, $4, $5}')
D_TOT=$(printf '%s' "${DF_LINE}" | awk '{print $1}')
D_FREE=$(printf '%s' "${DF_LINE}" | awk '{print $3}')
D_PCT=$(printf '%s' "${DF_LINE}" | awk '{print $4}')
[ -n "${D_TOT}" ] || D_TOT=0
[ -n "${D_FREE}" ] || D_FREE=0
RESZ="ожидает"
[ -f /var/lib/kos27/.disk_resized_ok ] && RESZ="OK"
BLK_LIST=""
for _bd in /sys/block/*; do
    [ -d "${_bd}" ] || continue
    _bn="${_bd##*/}"
    case "${_bn}" in loop*|ram*|zram*|sr*) continue ;; esac
    BLK_LIST="${BLK_LIST:+${BLK_LIST},}${_bn}"
done
DISK_DET="Свободно ${D_FREE}/${D_TOT} MB (${D_PCT:-?}, resize=${RESZ}, диски=${BLK_LIST:-нет})"
if [ "${D_FREE}" -lt 500 ] 2>/dev/null; then
    emit "FAIL" "DISK" "Диск C: и разделы" "Мало места! ${DISK_DET}"
elif [ "${D_FREE}" -lt 2000 ] 2>/dev/null; then
    emit "WARN" "DISK" "Диск C: и разделы" "${DISK_DET}"
else
    emit "OK" "DISK" "Диск C: и разделы" "${DISK_DET}"
fi

# 3b. Internal SATA HDD Health & Tuning (SMART / Temp / Reallocated / BFQ / APM — Seagate ST500LT012 safe!)
HDD_DEV=""
HDD_NAME=""
for bd in /sys/block/sd*; do
    [ -d "${bd}" ] || continue
    nm=$(basename "${bd}")
    rot=$(cat "${bd}/queue/rotational" 2>/dev/null || echo 0)
    rem=$(cat "${bd}/removable" 2>/dev/null || echo 1)
    if [ "${rot}" = "1" ] && [ "${rem}" = "0" ] && [ -b "/dev/${nm}" ]; then
        HDD_DEV="/dev/${nm}"
        HDD_NAME="${nm}"
        break
    fi
done
if [ -n "${HDD_DEV}" ]; then
    HDD_MOD=$(tr -d '\r\n|' < "/sys/block/${HDD_NAME}/device/model" 2>/dev/null | sed 's/  */ /g; s/^ //; s/ $//' || echo "SATA HDD")
    HDD_SCH=$(sed -n 's/.*\[\([^]]*\)\].*/\1/p' "/sys/block/${HDD_NAME}/queue/scheduler" 2>/dev/null || true)
    [ -n "${HDD_SCH}" ] || HDD_SCH=$(awk '{print $1}' "/sys/block/${HDD_NAME}/queue/scheduler" 2>/dev/null || echo "?")
    HDD_ST="OK"
    if command -v smartctl >/dev/null 2>&1; then
        SM_H=$(smartctl -H "${HDD_DEV}" 2>/dev/null || true)
        SM_A=$(smartctl -A "${HDD_DEV}" 2>/dev/null || true)
        SM_OK="OK"
        printf '%s' "${SM_H}" | grep -qi "FAILED" && SM_OK="FAIL"
        # Check ONLY real defect indicators (ignore Seagate encoded Raw_Read_Error_Rate / Seek_Error_Rate!)
        REALL=$(printf '%s\n' "${SM_A}" | awk '$1=="5"   || $2=="Reallocated_Sector_Ct"  {print $10+0; exit}')
        PEND=$( printf '%s\n' "${SM_A}" | awk '$1=="197" || $2=="Current_Pending_Sector" {print $10+0; exit}')
        UNCOR=$(printf '%s\n' "${SM_A}" | awk '$1=="198" || $2=="Offline_Uncorrectable"  {print $10+0; exit}')
        HTEMP=$(printf '%s\n' "${SM_A}" | awk '$1=="194" || $2=="Temperature_Celsius"    {print $10+0; exit}')
        [ -n "${REALL}" ] || REALL=0
        [ -n "${PEND}" ]  || PEND=0
        [ -n "${UNCOR}" ] || UNCOR=0
        HDD_MSG="${HDD_MOD} (${HDD_DEV}, ${HDD_SCH}${HTEMP:+, ${HTEMP}C}, bad=${REALL}/${PEND}/${UNCOR})"
        if [ "${SM_OK}" = "FAIL" ] || [ "${PEND}" -gt 0 ] || [ "${UNCOR}" -gt 0 ]; then
            HDD_ST="FAIL"
            HDD_MSG="Ошибки секторов SMART! ${HDD_MSG}"
        elif [ -n "${HTEMP}" ] && [ "${HTEMP}" -ge 55 ] 2>/dev/null; then
            HDD_ST="FAIL"
            HDD_MSG="Перегрев HDD (${HTEMP}C >= 55C)! ${HDD_MSG}"
        elif [ "${REALL}" -gt 0 ] || { [ -n "${HTEMP}" ] && [ "${HTEMP}" -ge 50 ] 2>/dev/null; }; then
            HDD_ST="WARN"
            HDD_MSG="Внимание SMART: ${HDD_MSG}"
        fi
    else
        HDD_MSG="${HDD_MOD} (${HDD_DEV}, sched=${HDD_SCH})"
    fi
    emit "${HDD_ST}" "HDD" "HDD SMART и 4K (AF)" "${HDD_MSG}"
else
    emit "WARN" "HDD" "HDD SMART и 4K (AF)" "Внутренний SATA HDD не обнаружен (проверьте AHCI в BIOS)"
fi

# 4. 3D Graphics / Intel HD 5500
GPU_MSG=""
GPU_ST="OK"
if [ -e /dev/dri/renderD128 ] || [ -e /dev/dri/card0 ]; then
    I915_ST="no"
    [ -d /sys/module/i915 ] && I915_ST="i915"
    VA_ST="нет"
    [ -f /usr/lib/x86_64-linux-gnu/dri/i965_drv_video.so ] && VA_ST="i965"
    VK_ST="нет"
    [ -f /usr/share/vulkan/icd.d/intel_icd.x86_64.json ] && VK_ST="ANV"
    GPU_MSG="DRI активен (${I915_ST}, Vulkan=${VK_ST}, VA-API=${VA_ST})"
    if [ ! -r /dev/dri/card0 ] && [ -e /dev/dri/card0 ]; then
        GPU_ST="WARN"
        GPU_MSG="Нет прав чтения /dev/dri/card0 (нажмите Автоисправление)"
    fi
elif grep -qw nomodeset /proc/cmdline 2>/dev/null; then
    GPU_ST="WARN"
    GPU_MSG="Загружен Safe Graphics (nomodeset) - 3D отключено"
else
    GPU_ST="WARN"
    GPU_MSG="Узел /dev/dri не найден (2D режим)"
fi
emit "${GPU_ST}" "GPU3D" "3D-графика (Mesa/Vulkan)" "${GPU_MSG}"

# 5. Displays (fb0 + HDMI/VGA/eDP)
FB_RES="нет"
if [ -r /sys/class/graphics/fb0/virtual_size ]; then
    FB_RES=$(tr ',' 'x' < /sys/class/graphics/fb0/virtual_size 2>/dev/null)
fi
FB_BPP=$(cat /sys/class/graphics/fb0/bits_per_pixel 2>/dev/null || echo "?")
CONNS=""
for d in /sys/class/drm/card*-*; do
    [ -r "${d}/status" ] || continue
    st=$(cat "${d}/status" 2>/dev/null || true)
    if [ "${st}" = "connected" ]; then
        nm=$(basename "${d}")
        nm="${nm#card*-}"
        if [ -z "${CONNS}" ]; then CONNS="${nm}"; else CONNS="${CONNS}, ${nm}"; fi
    fi
done
if [ -e /dev/fb0 ]; then
    emit "OK" "DISPLAY" "Экран / HDMI / VGA" "fb0: ${FB_RES} ${FB_BPP}bpp | Порты: ${CONNS:-не определены}"
else
    emit "WARN" "DISPLAY" "Экран / HDMI / VGA" "/dev/fb0 недоступен (headless или контейнер)"
fi

# 6. Audio System (PCH / HDMI / PulseAudio / ALSA)
AUD_ST="OK"
AUD_CARD=$(cat /tmp/kos27_audio_card 2>/dev/null || echo "?")
AUD_BACK=$(cat /tmp/kos27_audio_backend 2>/dev/null || echo "нет")
if [ ! -s /proc/asound/cards ]; then
    AUD_ST="FAIL"
    AUD_MSG="Звуковые карты не найдены (/proc/asound/cards пуст)"
elif [ ! -f /tmp/kos27_audio_ready ]; then
    AUD_ST="WARN"
    AUD_MSG="Ожидается инициализация звука (kos27-audio-init.sh)"
else
    if [ "${AUD_BACK}" = "pulse" ] && command -v pactl >/dev/null 2>&1; then
        DSINK=$(pactl get-default-sink 2>/dev/null || PULSE_SERVER=tcp:127.0.0.1 pactl get-default-sink 2>/dev/null || pactl info 2>/dev/null | awk -F': ' '/Default Sink:/{print $2; exit}' || true)
        if [ "${DSINK}" = "auto_null" ]; then
            AUD_ST="FAIL"
            AUD_MSG="PulseAudio на пустом выходе auto_null! Нажмите Автоисправление"
        elif [ -n "${DSINK}" ]; then
            AUD_MSG="Карта=${AUD_CARD}, PulseAudio=${DSINK}"
        elif [ -e "/dev/snd/pcmC${AUD_CARD}D0p" ]; then
            AUD_MSG="Карта=${AUD_CARD}, ALSA hardware OK (PA standby)"
        else
            AUD_ST="WARN"
            AUD_MSG="PulseAudio не отвечает (нажмите Автоисправление)"
        fi
    else
        AUD_MSG="Карта=${AUD_CARD}, ALSA dmix OK"
    fi
    if [ "${AUD_ST}" = "OK" ] && command -v amixer >/dev/null 2>&1 && [ "${AUD_CARD}" != "?" ]; then
        MASTER_PB=$(amixer -c "${AUD_CARD}" get Master 2>/dev/null | grep -i 'Playback' | grep '\[')
        if [ -n "${MASTER_PB}" ] && ! printf '%s\n' "${MASTER_PB}" | grep -q '\[on\]'; then
            AUD_ST="WARN"
            AUD_MSG="Канал Master выключен (Mute) на карте ${AUD_CARD}"
        fi
    fi
fi
emit "${AUD_ST}" "AUDIO" "Звук (PCH / HDMI / PA)" "${AUD_MSG}"

# 7. Setup Music & System WAV Sounds
SND_DIR="/usr/share/kos27/sounds"
WAV_MISS=0
WAV_CNT=0
for w in click connect ding error notify shutdown startup; do
    if [ -r "${SND_DIR}/${w}.wav" ]; then WAV_CNT=$((WAV_CNT + 1)); else WAV_MISS=$((WAV_MISS + 1)); fi
done
M4A_SZ=0
[ -r "${SND_DIR}/setup_music.m4a" ] && M4A_SZ=$(wc -c < "${SND_DIR}/setup_music.m4a" 2>/dev/null || echo 0)
if [ "${WAV_MISS}" -eq 0 ] && [ "${M4A_SZ}" -gt 1000000 ]; then
    emit "OK" "SOUNDS" "Музыка установки и звуки" "7/7 WAV, setup_music.m4a ($((M4A_SZ / 1024)) KB)"
elif [ "${M4A_SZ}" -eq 0 ] && [ "${WAV_CNT}" -eq 0 ]; then
    emit "WARN" "SOUNDS" "Музыка установки и звуки" "Файлы в ${SND_DIR} не найдены"
else
    emit "WARN" "SOUNDS" "Музыка установки и звуки" "WAV=${WAV_CNT}/7, setup_music.m4a=$((M4A_SZ / 1024)) KB"
fi

# 8. Input Devices (Keyboard / Touchpad / Mouse)
EV_CNT=0
for ev in /dev/input/event*; do
    [ -r "${ev}" ] && EV_CNT=$((EV_CNT + 1))
done
if [ "${EV_CNT}" -gt 0 ]; then
    emit "OK" "INPUT" "Клавиатура и мышь/тачпад" "Доступно устройств ввода: ${EV_CNT}"
else
    emit "WARN" "INPUT" "Клавиатура и мышь/тачпад" "Нет доступных /dev/input/event*"
fi

# 9. Network & Wi-Fi
NM_ST="нет"
if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then
    systemctl is-active --quiet NetworkManager 2>/dev/null && NM_ST="активен" || NM_ST="остановлен"
fi
WIFI_BLK="нет"
if command -v rfkill >/dev/null 2>&1; then
    rfkill list wifi 2>/dev/null | grep -qi "yes" && WIFI_BLK="ЗАБЛОКИРОВАН" || WIFI_BLK="OK"
fi
IP_INFO=$(ip -4 -o addr show scope global 2>/dev/null | awk '{print $2":"$4}' | head -n 2 | tr '\n' ' ')
if [ "${WIFI_BLK}" = "ЗАБЛОКИРОВАН" ]; then
    emit "WARN" "NET" "Сеть и Wi-Fi" "Wi-Fi заблокирован rfkill (Автоисправление или Fn+F12)"
elif [ -n "${IP_INFO}" ]; then
    emit "OK" "NET" "Сеть и Wi-Fi" "IP: ${IP_INFO} (NM=${NM_ST})"
else
    emit "WARN" "NET" "Сеть и Wi-Fi" "Нет подключения (NM=${NM_ST}, rfkill=${WIFI_BLK})"
fi

# 10. Bluetooth
if command -v bluetoothctl >/dev/null 2>&1; then
    BT_BLK="OK"
    command -v rfkill >/dev/null 2>&1 && rfkill list bluetooth 2>/dev/null | grep -qi "yes" && BT_BLK="ЗАБЛОКИРОВАН"
    BT_PWR=$(bluetoothctl show 2>/dev/null | awk -F': ' '/Powered:/{print $2; exit}')
    if [ "${BT_BLK}" = "ЗАБЛОКИРОВАН" ]; then
        emit "WARN" "BT" "Bluetooth" "Заблокирован rfkill - нажмите Автоисправление"
    elif [ "${BT_PWR}" = "yes" ]; then
        emit "OK" "BT" "Bluetooth" "Адаптер включён (Powered: yes)"
    else
        emit "WARN" "BT" "Bluetooth" "Адаптер выключен или не обнаружен (${BT_PWR:-нет})"
    fi
else
    emit "WARN" "BT" "Bluetooth" "Утилита bluetoothctl не установлена"
fi

# 11. Webcam, Microphone & mpv
CAM_CNT=0
for vd in /dev/video*; do
    [ -e "${vd}" ] && CAM_CNT=$((CAM_CNT + 1))
done
MIC_ST="нет"
if command -v arecord >/dev/null 2>&1 && arecord -l 2>/dev/null | grep -q '^card '; then
    MIC_ST="OK"
fi
MPV_ST="нет"
command -v mpv >/dev/null 2>&1 && MPV_ST="OK"
if [ "${CAM_CNT}" -gt 0 ] && [ "${MIC_ST}" = "OK" ] && [ "${MPV_ST}" = "OK" ]; then
    emit "OK" "MEDIA" "Камера, микрофон и mpv" "Камер: ${CAM_CNT}, микрофон=OK, mpv=OK"
elif [ "${MPV_ST}" = "нет" ]; then
    emit "FAIL" "MEDIA" "Камера, микрофон и mpv" "Не установлен mpv! (камер=${CAM_CNT}, микр=${MIC_ST})"
else
    emit "WARN" "MEDIA" "Камера, микрофон и mpv" "Камер: ${CAM_CNT}, микрофон=${MIC_ST}, mpv=${MPV_ST}"
fi

# 12. VPN (Happ Desktop + sing-box + TUN)
SB_ST="нет"
[ -x /usr/local/bin/sing-box ] && SB_ST="OK"
HAPP_ST="нет"
for hc in /usr/local/bin/happ-desktop-bin /usr/bin/Happ /usr/bin/happ /opt/happ/Happ /opt/happ/happ /opt/Happ/Happ; do
    if [ -x "${hc}" ]; then HAPP_ST="OK"; break; fi
done
TUN_ST="нет"
[ -e /dev/net/tun ] && TUN_ST="OK"
VPN_RUN="выкл"
if [ -f /tmp/kos27_vpn.pid ]; then
    VPID=$(cat /tmp/kos27_vpn.pid 2>/dev/null || echo 0)
    [ -n "${VPID}" ] && kill -0 "${VPID}" 2>/dev/null && VPN_RUN="ПОДКЛЮЧЁН"
fi
if [ "${SB_ST}" = "OK" ] && [ "${TUN_ST}" = "OK" ]; then
    emit "OK" "VPN" "VPN (Happ / sing-box)" "Happ=${HAPP_ST}, sing-box=OK, tun=OK, статус=${VPN_RUN}"
else
    emit "WARN" "VPN" "VPN (Happ / sing-box)" "Happ=${HAPP_ST}, sing-box=${SB_ST}, tun=${TUN_ST}, статус=${VPN_RUN}"
fi

# 13. Gaming Stack (Wine, Java 17, Steam, kosuser)
WINE_ST="нет"; command -v wine >/dev/null 2>&1 && WINE_ST="OK"
JAVA_ST="нет"; command -v java >/dev/null 2>&1 && JAVA_ST="OK"
STEAM_ST="нет"; { [ -x /usr/games/steam ] || command -v steam >/dev/null 2>&1; } && STEAM_ST="OK"
USER_ST="нет"; id -u kosuser >/dev/null 2>&1 && USER_ST="OK"
if [ "${WINE_ST}" = "OK" ] && [ "${JAVA_ST}" = "OK" ] && [ "${STEAM_ST}" = "OK" ] && [ "${USER_ST}" = "OK" ]; then
    emit "OK" "GAMING" "Игры (Wine/Java/Steam)" "wine=OK, java=OK, steam=OK, kosuser=OK"
else
    emit "WARN" "GAMING" "Игры (Wine/Java/Steam)" "wine=${WINE_ST}, java=${JAVA_ST}, steam=${STEAM_ST}, kosuser=${USER_ST}"
fi

# 14. KOSRAR & Universal File Support
ARC_OK=""
ARC_MISS=""
for tool in 7z unzip zip tar cabextract zstd; do
    if command -v "${tool}" >/dev/null 2>&1; then ARC_OK="${ARC_OK}${tool} "; else ARC_MISS="${ARC_MISS}${tool} "; fi
done
if command -v unrar >/dev/null 2>&1; then ARC_OK="${ARC_OK}unrar ";
elif command -v unrar-free >/dev/null 2>&1; then ARC_OK="${ARC_OK}unrar-free ";
else ARC_MISS="${ARC_MISS}unrar "; fi
PIL_ST="нет"
python3 -c "import PIL" >/dev/null 2>&1 && PIL_ST="OK"
if [ -z "${ARC_MISS}" ] && [ "${PIL_ST}" = "OK" ]; then
    emit "OK" "KOSRAR" "Архиватор и файлы (PIL)" "Все утилиты OK (${ARC_OK}PIL=OK)"
else
    emit "WARN" "KOSRAR" "Архиватор и файлы (PIL)" "Нет: ${ARC_MISS:-ничего} | Pillow=${PIL_ST}"
fi

# 14b. Printer & Scanner (CUPS + Panasonic KX-MB1500 mccgdi)
PRN_ST="OK"
CUPS_ST="нет"
if command -v lpstat >/dev/null 2>&1 && lpstat -r 2>/dev/null | grep -qi "is running"; then CUPS_ST="OK"; fi
MCCGDI_ST="нет"
if [ -x /usr/lib/cups/filter/L_H0JDGCZAZ ] || ls /usr/share/cups/model/Panasonic/*1500*.ppd* >/dev/null 2>&1; then
    MCCGDI_ST="OK"
fi
USB_PRN="нет"
if command -v lsusb >/dev/null 2>&1 && lsusb 2>/dev/null | grep -qi "04da:"; then USB_PRN="Panasonic"; fi
if [ "${CUPS_ST}" = "OK" ]; then
    emit "OK" "PRINTER" "Принтер (CUPS / KX-MB1500)" "CUPS=OK, mccgdi=${MCCGDI_ST}, USB=${USB_PRN}"
else
    emit "WARN" "PRINTER" "Принтер (CUPS / KX-MB1500)" "CUPS=${CUPS_ST}, mccgdi=${MCCGDI_ST}, USB=${USB_PRN}"
fi

# 14c. Browser Sandbox & Software Store (kosuser + userns + APT)
SBX_USER="нет"; id -u kosuser >/dev/null 2>&1 && SBX_USER="OK"
SBX_NS=$(cat /proc/sys/kernel/unprivileged_userns_clone 2>/dev/null || echo 1)
PKG_SH="нет"; [ -x /usr/local/bin/kos27-pkg.sh ] && PKG_SH="OK"
if [ "${SBX_USER}" = "OK" ] && [ "${SBX_NS}" = "1" ] && [ "${PKG_SH}" = "OK" ]; then
    emit "OK" "SANDBOX" "Песочница и Магазин ОС" "Chromium=kosuser(sandbox), userns=1, Магазин/.deb=OK"
else
    emit "WARN" "SANDBOX" "Песочница и Магазин ОС" "kosuser=${SBX_USER}, userns=${SBX_NS}, pkg=${PKG_SH}"
fi

# 15. Core OS Scripts & Desktop Tools
SCR_OK=0
SCR_MISS=0
for sf in kos27-shell kos27-init.sh kos27-audio-init.sh kos27-xorg-prep.sh kos27-display.sh \
          kos27-vpn.py kos27-browser.sh kos27-xsession.sh kos27-autoresize.sh kos27-disks.sh \
          kos27-install-disk.sh kos27-video.sh kos27-3dtest.sh kos27-wine.sh kos27-java.sh \
          kos27-steam.sh kos27-gameboost.sh kos27-archive.sh kos27-img2rgb.py kos27-file2txt.py kos27-check.sh kos27-desktop-x11.sh kos27-xapp.sh kos27-av.py kos27-hdd-tune.sh kos27-happ.sh kos27-office.py kos27-printer.sh kos27-render-print.py kos27-pkg.sh; do
    if [ -x "/usr/local/bin/${sf}" ]; then SCR_OK=$((SCR_OK + 1)); else SCR_MISS=$((SCR_MISS + 1)); fi
done
CVT_ST="нет"; (command -v cvt >/dev/null 2>&1 || command -v xcvt >/dev/null 2>&1) && CVT_ST="OK"
CHR_ST="нет"; command -v chromium >/dev/null 2>&1 && CHR_ST="OK"
if [ "${SCR_MISS}" -eq 0 ] && [ "${CVT_ST}" = "OK" ] && [ "${CHR_ST}" = "OK" ]; then
    emit "OK" "TOOLS" "Скрипты и утилиты ОС" "Скрипты=${SCR_OK}/30, cvt=OK, chromium=OK"
else
    emit "WARN" "TOOLS" "Скрипты и утилиты ОС" "Скрипты=${SCR_OK}/30, cvt=${CVT_ST}, chromium=${CHR_ST}"
fi

# 16. Game Boost & Crash Logs
GB_ST="ВЫКЛ"
[ -f /tmp/kos27_gameboost_on ] && GB_ST="ВКЛ"
CRASH_N=0
if [ -r /var/log/kos27-crash.log ]; then
    CRASH_N=$(grep -c '\[KOS27 BSOD\]' /var/log/kos27-crash.log 2>/dev/null || true)
    [ -n "${CRASH_N}" ] || CRASH_N=0
fi
CFG_ST="нет"
[ -r /var/lib/kos27/config.ini ] && CFG_ST="OK"
if [ "${CRASH_N}" -gt 0 ] 2>/dev/null; then
    emit "WARN" "LOGS" "Логи сбоев и Game Boost" "Записей BSOD: ${CRASH_N} | config=${CFG_ST} | BOOST=${GB_ST}"
else
    emit "OK" "LOGS" "Логи сбоев и Game Boost" "Сбоев BSOD нет (0) | config=${CFG_ST} | BOOST=${GB_ST}"
fi

# Final summary row
if [ "${MODE}" = "pipe" ]; then
    printf 'SUM|%d|%d|%d|%s\n' "${OK_CNT}" "${WARN_CNT}" "${FAIL_CNT}" "${FIX_LOG}"
elif [ "${MODE}" = "save" ]; then
    mkdir -p "$(dirname "${SAVE_PATH}")" 2>/dev/null || true
    {
        echo "=============================================================="
        echo "  KOS27 v20.5 - Отчёт автоматической проверки системы"
        echo "  Дата: $(date '+%Y-%m-%d %H:%M:%S')"
        echo "  Итог: OK=${OK_CNT} | WARN=${WARN_CNT} | FAIL=${FAIL_CNT}"
        [ -n "${FIX_LOG}" ] && echo "  Автоисправления: ${FIX_LOG}"
        echo "=============================================================="
        printf '%s' "${REPORT_BUF}"
    } > "${SAVE_PATH}" 2>/dev/null || { echo "ERR|Не удалось сохранить ${SAVE_PATH}"; exit 1; }
    echo "OK|${SAVE_PATH}"
else
    echo "--------------------------------------------------------------"
    echo "ИТОГ: OK=${OK_CNT} | ПРЕДУПРЕЖДЕНИЙ=${WARN_CNT} | ОШИБОК=${FAIL_CNT}"
    if [ -n "${FIX_LOG}" ]; then
        echo "Автоисправления выполнены: ${FIX_LOG}"
    fi
fi
exit 0
