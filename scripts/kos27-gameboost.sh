#!/bin/sh
# KOS27 v18.0 Game Boost — Max CPU/Turbo + Intel HD 5500 GPU Boost + Free RAM for Games (Steam/Wine/Minecraft)
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin

CMD="${1:-status}"
FLAG="/tmp/kos27_gameboost_on"
GPU_ORIG="/tmp/kos27_gpu_min_orig"

read_cpu_mhz() {
    if [ -r /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq ]; then
        khz=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2>/dev/null || echo 0)
        echo $((khz / 1000))
    else
        echo "2200"
    fi
}

read_cpu_gov() {
    cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null || echo "default"
}

if [ "${CMD}" = "on" ]; then
    # 1. CPU Performance Governor on all cores
    for g in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
        [ -w "${g}" ] && echo performance > "${g}" 2>/dev/null || true
    done

    # 2. Intel P-State Turbo Boost ON + higher min perf floor (Core i5-5200U up to 2.7 GHz!)
    [ -w /sys/devices/system/cpu/intel_pstate/no_turbo ] && echo 0 > /sys/devices/system/cpu/intel_pstate/no_turbo 2>/dev/null || true
    [ -w /sys/devices/system/cpu/intel_pstate/min_perf_pct ] && echo 65 > /sys/devices/system/cpu/intel_pstate/min_perf_pct 2>/dev/null || true

    # 3. Intel HD 5500 GPU min clock boost (reduces frame-time stutters!)
    if [ -w /sys/class/drm/card0/gt_min_freq_mhz ]; then
        if [ ! -f "${GPU_ORIG}" ]; then
            cat /sys/class/drm/card0/gt_min_freq_mhz > "${GPU_ORIG}" 2>/dev/null || true
        fi
        TARGET_GPU=$(cat /sys/class/drm/card0/gt_RP0_freq_mhz 2>/dev/null || cat /sys/class/drm/card0/gt_max_freq_mhz 2>/dev/null || true)
        if [ -n "${TARGET_GPU}" ] && [ "${TARGET_GPU}" -gt 400 ] 2>/dev/null; then
            BOOST_MIN=$((TARGET_GPU * 75 / 100))
            echo "${BOOST_MIN}" > /sys/class/drm/card0/gt_min_freq_mhz 2>/dev/null || true
        fi
    fi

    # 4. Drop page cache & minimize swap pressure for maximum free RAM
    sync 2>/dev/null || true
    echo 3 > /proc/sys/vm/drop_caches 2>/dev/null || true
    echo 1 > /proc/sys/vm/swappiness 2>/dev/null || true

    touch "${FLAG}" 2>/dev/null || true
    echo "ON|$(read_cpu_mhz)|$(read_cpu_gov)"
    exit 0
fi

if [ "${CMD}" = "off" ]; then
    # Restore laptop battery-friendly governors & clocks
    for g in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
        if [ -w "${g}" ]; then
            echo powersave > "${g}" 2>/dev/null || echo schedutil > "${g}" 2>/dev/null || true
        fi
    done
    [ -w /sys/devices/system/cpu/intel_pstate/min_perf_pct ] && echo 15 > /sys/devices/system/cpu/intel_pstate/min_perf_pct 2>/dev/null || true
    if [ -w /sys/class/drm/card0/gt_min_freq_mhz ] && [ -r "${GPU_ORIG}" ]; then
        ORIG_MHZ=$(cat "${GPU_ORIG}" 2>/dev/null || true)
        [ -n "${ORIG_MHZ}" ] && echo "${ORIG_MHZ}" > /sys/class/drm/card0/gt_min_freq_mhz 2>/dev/null || true
    fi
    echo 5 > /proc/sys/vm/swappiness 2>/dev/null || true
    rm -f "${FLAG}" 2>/dev/null || true
    echo "OFF|$(read_cpu_mhz)|$(read_cpu_gov)"
    exit 0
fi

if [ -f "${FLAG}" ]; then
    echo "ON|$(read_cpu_mhz)|$(read_cpu_gov)"
else
    echo "OFF|$(read_cpu_mhz)|$(read_cpu_gov)"
fi
