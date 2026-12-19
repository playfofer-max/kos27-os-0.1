#!/bin/sh
# KOS27 v20.5 Display Manager — HDMI & VGA High-Resolution (1080p / 2K / 4K) + HDMI Audio
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
unset PULSE_SERVER 2>/dev/null || true

CFG="/var/lib/kos27/display.conf"
CMD="${1:-status}"

load_cfg() {
    DISP_MODE="auto"
    DISP_RES="auto"
    DISP_AUDIO="pch"
    if [ -r "${CFG}" ]; then
        # shellcheck disable=SC1090
        . "${CFG}" 2>/dev/null || true
    fi
}

save_cfg() {
    mkdir -p /var/lib/kos27
    cat > "${CFG}" << EOF
DISP_MODE="${DISP_MODE}"
DISP_RES="${DISP_RES}"
DISP_AUDIO="${DISP_AUDIO}"
EOF
}

classify_conn() {
    case "$1" in
        *eDP*|*LVDS*|*DSI*) echo "LAPTOP" ;;
        *HDMI*)             echo "HDMI" ;;
        *VGA*)              echo "VGA" ;;
        *DP*|*DisplayPort*) echo "DP" ;;
        *)                  echo "EXT" ;;
    esac
}

# Picks the highest-pixel-count mode from a DRM connector's /modes file
max_drm_mode() {
    MF="$1"
    [ -r "${MF}" ] || { echo ""; return; }
    awk -F'[xp@]' '
        /^[0-9]+x[0-9]+/ {
            w = $1 + 0; h = $2 + 0; area = w * h;
            if (area > best_area) { best_area = area; best = w "x" h; }
        }
        END { print best }
    ' "${MF}" 2>/dev/null
}

apply_audio_route() {
    TARGET="${1:-pch}"
    if [ "${TARGET}" = "hdmi" ]; then
        if pactl info >/dev/null 2>&1; then
            # Activate HDMI profile on Intel Broadwell HDA HDMI card if currently off
            CARD_NAME=$(pactl list short cards 2>/dev/null | awk 'tolower($2) ~ /hdmi/ {print $2; exit}')
            if [ -n "${CARD_NAME}" ]; then
                for prof in output:hdmi-stereo output:hdmi-stereo-extra1 output:hdmi-stereo-extra2 output:hdmi-surround; do
                    if pactl set-card-profile "${CARD_NAME}" "${prof}" >/dev/null 2>&1; then
                        break
                    fi
                done
            fi
            HDMI_SINK=$(pactl list short sinks 2>/dev/null | awk 'tolower($2) ~ /hdmi/ {print $2; exit}')
            if [ -n "${HDMI_SINK}" ]; then
                pactl set-default-sink "${HDMI_SINK}" 2>/dev/null || true
                pactl set-sink-mute "${HDMI_SINK}" 0 2>/dev/null || true
                pactl set-sink-volume "${HDMI_SINK}" 85% 2>/dev/null || true
                for inp in $(pactl list short sink-inputs 2>/dev/null | awk '{print $1}'); do
                    pactl move-sink-input "${inp}" "${HDMI_SINK}" 2>/dev/null || true
                done
                echo "OK|HDMI"
                return 0
            fi
        fi
        echo "ERR|HDMI audio unavailable"
        return 1
    else
        if pactl info >/dev/null 2>&1; then
            ANALOG_SINK=$(pactl list short sinks 2>/dev/null | awk 'tolower($2) ~ /analog/ {print $2; exit}')
            if [ -n "${ANALOG_SINK}" ]; then
                pactl set-default-sink "${ANALOG_SINK}" 2>/dev/null || true
                pactl set-sink-mute "${ANALOG_SINK}" 0 2>/dev/null || true
                for inp in $(pactl list short sink-inputs 2>/dev/null | awk '{print $1}'); do
                    pactl move-sink-input "${inp}" "${ANALOG_SINK}" 2>/dev/null || true
                done
            fi
        fi
        echo "OK|PCH"
        return 0
    fi
}

# Ensures a requested WxH mode exists on an Xorg output (injects CVT modeline for VGA / bad-EDID monitors!)
ensure_xrandr_mode() {
    OUT="$1"
    WANT="$2"
    [ -n "${OUT}" ] || return 1
    [ -n "${WANT}" ] || return 1
    [ "${WANT}" = "auto" ] && return 1

    # Check if xrandr already knows this exact resolution on this output
    if xrandr --query 2>/dev/null | awk -v o="${OUT}" -v m="${WANT}" '
        $1 == o && $2 == "connected" { inside=1; next }
        inside && /^[^ ]/ { inside=0 }
        inside && $1 == m { found=1; exit }
        END { exit(found ? 0 : 1) }
    '; then
        echo "${WANT}"
        return 0
    fi

    # Synthesize a VESA CVT modeline (huge lifesaver for VGA cables/monitors with missing EDID!)
    W=$(echo "${WANT}" | cut -dx -f1)
    H=$(echo "${WANT}" | cut -dx -f2)
    RATE="60"
    # Intel HD 5500 HDMI 1.4 supports 4K at 30Hz (not 60Hz)
    if [ "${W}" -ge 3840 ] 2>/dev/null; then
        RATE="30"
    fi

    CVT_BIN=$(command -v cvt 2>/dev/null || command -v xcvt 2>/dev/null || true)
    if [ -n "${CVT_BIN}" ]; then
        ML=$("${CVT_BIN}" "${W}" "${H}" "${RATE}" 2>/dev/null | awk '/Modeline/{ $1=""; sub(/^ /, ""); print; exit }')
        if [ -n "${ML}" ]; then
            MNAME="KOS_${W}x${H}_${RATE}"
            MPARAMS=$(echo "${ML}" | sed 's/^"[^"]*"[[:space:]]*//')
            # shellcheck disable=SC2086
            xrandr --newmode "${MNAME}" ${MPARAMS} >/dev/null 2>&1 || true
            if xrandr --addmode "${OUT}" "${MNAME}" >/dev/null 2>&1; then
                echo "${MNAME}"
                return 0
            fi
        fi
    fi
    return 1
}

if [ "${CMD}" = "status" ]; then
    for d in /sys/class/drm/card*-*; do
        [ -d "${d}" ] || continue
        [ -r "${d}/status" ] || continue
        base=$(basename "${d}")
        conn="${base#card*-}"
        ctype=$(classify_conn "${conn}")
        st=$(cat "${d}/status" 2>/dev/null || echo "disconnected")
        maxm=""
        if [ "${st}" = "connected" ]; then
            maxm=$(max_drm_mode "${d}/modes")
        fi
        echo "${conn}|${ctype}|${st}|${maxm}"
    done
    exit 0
fi

if [ "${CMD}" = "audio" ]; then
    load_cfg
    DISP_AUDIO="${2:-pch}"
    save_cfg
    apply_audio_route "${DISP_AUDIO}"
    exit 0
fi

if [ "${CMD}" = "apply-drm" ]; then
    load_cfg
    [ -n "${2:-}" ] && DISP_MODE="$2"
    [ -n "${3:-}" ] && DISP_RES="$3"
    [ -n "${4:-}" ] && DISP_AUDIO="$4"
    save_cfg

    if command -v pgrep >/dev/null 2>&1 && pgrep -x Xorg >/dev/null 2>&1; then
        apply_audio_route "${DISP_AUDIO}" >/dev/null 2>&1 || true
        X_EXT=0
        for d in /sys/class/drm/card*-*; do
            [ -r "${d}/status" ] || continue
            conn="${d##*/card*-}"
            if [ "$(classify_conn "${conn}")" != "LAPTOP" ] && [ "$(cat "${d}/status" 2>/dev/null)" = "connected" ]; then
                X_EXT=$((X_EXT + 1))
            fi
        done
        if [ "${DISP_MODE}" = "external" ] && [ "${X_EXT}" -eq 0 ]; then
            echo "NOEXT|LAPTOP"
        else
            echo "OK|X11|${DISP_MODE}"
        fi
        exit 0
    fi

    # Discover internal & connected external DRM connectors
    INT_PATH=""
    EXT_CONN_CNT=0
    for d in /sys/class/drm/card*-*; do
        [ -d "${d}" ] || continue
        [ -r "${d}/status" ] || continue
        base=$(basename "${d}")
        conn="${base#card*-}"
        ctype=$(classify_conn "${conn}")
        st=$(cat "${d}/status" 2>/dev/null || echo "disconnected")
        if [ "${ctype}" = "LAPTOP" ]; then
            INT_PATH="${d}"
        else
            if [ "${st}" = "connected" ]; then
                EXT_CONN_CNT=$((EXT_CONN_CNT + 1))
            fi
        fi
    done

    # Always keep external connectors in detect mode unless user explicitly forced laptop-only
    for d in /sys/class/drm/card*-*; do
        [ -d "${d}" ] || continue
        [ -w "${d}/status" ] || continue
        base=$(basename "${d}")
        conn="${base#card*-}"
        ctype=$(classify_conn "${conn}")
        if [ "${ctype}" != "LAPTOP" ]; then
            if [ "${DISP_MODE}" = "laptop" ]; then
                echo off > "${d}/status" 2>/dev/null || true
            else
                echo detect > "${d}/status" 2>/dev/null || true
            fi
        fi
    done

    # Re-check external after re-enabling detect
    EXT_CONN_CNT=0
    EXT_MAX=""
    for d in /sys/class/drm/card*-*; do
        [ -d "${d}" ] || continue
        [ -r "${d}/status" ] || continue
        base=$(basename "${d}")
        conn="${base#card*-}"
        ctype=$(classify_conn "${conn}")
        if [ "${ctype}" != "LAPTOP" ]; then
            st=$(cat "${d}/status" 2>/dev/null || echo "disconnected")
            if [ "${st}" = "connected" ]; then
                EXT_CONN_CNT=$((EXT_CONN_CNT + 1))
                [ -z "${EXT_MAX}" ] && EXT_MAX=$(max_drm_mode "${d}/modes")
            fi
        fi
    done

    if [ "${DISP_MODE}" = "external" ] && [ "${EXT_CONN_CNT}" -gt 0 ]; then
        # Turn off internal eDP so i915drmfb jumps to native external HDMI/VGA high-res!
        if [ -n "${INT_PATH}" ] && [ -w "${INT_PATH}/status" ]; then
            echo off > "${INT_PATH}/status" 2>/dev/null || true
        fi
        sleep 0.3
        # Try fbset if user requested a specific resolution and virtual fb supports it
        if [ "${DISP_RES}" != "auto" ] && command -v fbset >/dev/null 2>&1; then
            RW=$(echo "${DISP_RES}" | cut -dx -f1)
            RH=$(echo "${DISP_RES}" | cut -dx -f2)
            fbset -xres "${RW}" -yres "${RH}" >/dev/null 2>&1 || true
        elif [ -n "${EXT_MAX}" ] && command -v fbset >/dev/null 2>&1; then
            RW=$(echo "${EXT_MAX}" | cut -dx -f1)
            RH=$(echo "${EXT_MAX}" | cut -dx -f2)
            fbset -xres "${RW}" -yres "${RH}" >/dev/null 2>&1 || true
        fi
        apply_audio_route "${DISP_AUDIO}" >/dev/null 2>&1 || true
        echo "OK|EXT|${EXT_MAX:-auto}"
    else
        # Safety: ensure internal laptop screen is ON
        if [ -n "${INT_PATH}" ] && [ -w "${INT_PATH}/status" ]; then
            echo detect > "${INT_PATH}/status" 2>/dev/null || true
        fi
        apply_audio_route "${DISP_AUDIO}" >/dev/null 2>&1 || true
        if [ "${DISP_MODE}" = "external" ] && [ "${EXT_CONN_CNT}" -eq 0 ]; then
            echo "NOEXT|LAPTOP"
        else
            echo "OK|${DISP_MODE}|${EXT_CONN_CNT}"
        fi
    fi
    exit 0
fi

if [ "${CMD}" = "apply-xrandr" ]; then
    export DISPLAY="${DISPLAY:-:0}"
    load_cfg
    command -v xrandr >/dev/null 2>&1 || exit 0

    # Parse connected Xorg outputs
    INT_OUT=""
    EXT_OUT=""
    for out in $(xrandr --query 2>/dev/null | awk '$2 == "connected" {print $1}'); do
        case "${out}" in
            eDP*|LVDS*|DSI*) [ -z "${INT_OUT}" ] && INT_OUT="${out}" ;;
            HDMI*)           EXT_OUT="${out}" ;; # Prefer HDMI if both HDMI and VGA exist
            VGA*|DP*)        [ -z "${EXT_OUT}" ] && EXT_OUT="${out}" ;;
        esac
    done

    apply_laptop_panel() {
        OUT="$1"
        WANT="$2"
        OFF_EXT="${3:-}"
        [ -n "${OUT}" ] || return 0
        OFF_ARGS=""
        [ -n "${OFF_EXT}" ] && OFF_ARGS="--output ${OFF_EXT} --off"

        # Native 1:1 mode (sharpest pixels on 1366x768 panel)
        if [ -z "${WANT}" ] || [ "${WANT}" = "auto" ]; then
            # shellcheck disable=SC2086
            xrandr ${OFF_ARGS} --output "${OUT}" --auto --scale 1x1 --panning 0x0 --primary >/dev/null 2>&1 || \
                xrandr ${OFF_ARGS} --output "${OUT}" --auto --scale 1x1 --primary >/dev/null 2>&1 || true
            return 0
        fi

        # If laptop panel natively lists this exact mode (e.g. 1280x720 or FHD panel), use it 1:1
        if xrandr --query 2>/dev/null | awk -v o="${OUT}" -v m="${WANT}" '
            $1 == o && $2 == "connected" { inside=1; next }
            inside && /^[^ ]/ { inside=0 }
            inside && $1 == m { found=1; exit }
            END { exit(found ? 0 : 1) }
        '; then
            # shellcheck disable=SC2086
            xrandr ${OFF_ARGS} --output "${OUT}" --mode "${WANT}" --scale 1x1 --panning 0x0 --primary >/dev/null 2>&1 && return 0
        fi

        # Virtual Super-Resolution (GPU bilinear downscaling on Intel HD 5500 + panning to unlock full cursor area!)
        # shellcheck disable=SC2086
        xrandr ${OFF_ARGS} --output "${OUT}" --auto --scale-from "${WANT}" --filter bilinear --panning "${WANT}" --primary >/dev/null 2>&1 || \
            xrandr ${OFF_ARGS} --output "${OUT}" --auto --scale-from "${WANT}" --panning "${WANT}" --primary >/dev/null 2>&1 || \
            xrandr ${OFF_ARGS} --output "${OUT}" --auto --scale-from "${WANT}" --primary >/dev/null 2>&1 || \
            xrandr ${OFF_ARGS} --output "${OUT}" --auto --scale 1x1 --panning 0x0 --primary >/dev/null 2>&1 || true
    }

    # Nothing external connected -> apply chosen native or Super-Resolution right on the laptop screen!
    if [ -z "${EXT_OUT}" ]; then
        apply_laptop_panel "${INT_OUT}" "${DISP_RES}" ""
        exit 0
    fi

    # Resolve target mode for external HDMI / VGA display (with CVT modeline injection!)
    EXT_MODE_ARGS="--auto"
    if [ "${DISP_RES}" != "auto" ]; then
        MNAME=$(ensure_xrandr_mode "${EXT_OUT}" "${DISP_RES}" 2>/dev/null || true)
        if [ -n "${MNAME}" ]; then
            EXT_MODE_ARGS="--mode ${MNAME}"
        fi
    fi

    case "${DISP_MODE}" in
        laptop)
            apply_laptop_panel "${INT_OUT}" "${DISP_RES}" "${EXT_OUT}"
            ;;
        external)
            if [ -n "${INT_OUT}" ]; then
                # shellcheck disable=SC2086
                xrandr --output "${INT_OUT}" --off --output "${EXT_OUT}" ${EXT_MODE_ARGS} --scale 1x1 --panning 0x0 --primary >/dev/null 2>&1 || \
                    xrandr --output "${INT_OUT}" --off --output "${EXT_OUT}" --auto --primary >/dev/null 2>&1 || true
            else
                # shellcheck disable=SC2086
                xrandr --output "${EXT_OUT}" ${EXT_MODE_ARGS} --primary >/dev/null 2>&1 || \
                    xrandr --output "${EXT_OUT}" --auto --primary >/dev/null 2>&1 || true
            fi
            ;;
        mirror)
            if [ -n "${INT_OUT}" ]; then
                # Render at external high-res and scale down cleanly onto laptop panel so HDMI/VGA stays crisp!
                TARGET_SCALE="${DISP_RES}"
                if [ "${TARGET_SCALE}" = "auto" ]; then
                    TARGET_SCALE=$(xrandr --query 2>/dev/null | awk -v o="${EXT_OUT}" '
                        $1 == o && $2 == "connected" { inside=1; next }
                        inside && /^[^ ]/ { inside=0 }
                        inside && /^[[:space:]]+[0-9]+x[0-9]+/ { print $1; exit }
                    ')
                fi
                # shellcheck disable=SC2086
                xrandr --output "${EXT_OUT}" ${EXT_MODE_ARGS} --scale 1x1 --panning 0x0 --primary \
                       --output "${INT_OUT}" --auto --same-as "${EXT_OUT}" ${TARGET_SCALE:+--scale-from "${TARGET_SCALE}"} >/dev/null 2>&1 || \
                    xrandr --output "${EXT_OUT}" --auto --primary --output "${INT_OUT}" --auto --same-as "${EXT_OUT}" >/dev/null 2>&1 || true
            else
                # shellcheck disable=SC2086
                xrandr --output "${EXT_OUT}" ${EXT_MODE_ARGS} --primary >/dev/null 2>&1 || true
            fi
            ;;
        *)
            # auto: External HDMI/VGA as primary at high-res + Laptop extended to the left
            if [ -n "${INT_OUT}" ]; then
                # shellcheck disable=SC2086
                xrandr --output "${EXT_OUT}" ${EXT_MODE_ARGS} --scale 1x1 --panning 0x0 --primary \
                       --output "${INT_OUT}" --auto --scale 1x1 --panning 0x0 --left-of "${EXT_OUT}" >/dev/null 2>&1 || \
                    xrandr --output "${EXT_OUT}" --auto --primary --output "${INT_OUT}" --auto --scale 1x1 --panning 0x0 --left-of "${EXT_OUT}" >/dev/null 2>&1 || true
            else
                # shellcheck disable=SC2086
                xrandr --output "${EXT_OUT}" ${EXT_MODE_ARGS} --primary >/dev/null 2>&1 || true
            fi
            ;;
    esac
    exit 0
fi
