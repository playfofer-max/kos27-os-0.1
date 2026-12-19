#!/bin/sh
# KOS27 v20.5 Game Boost — Precision Intel Core i5-5200U (Broadwell-U 2.7 GHz) + HD 5500 (900 MHz) Tuning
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

set_sata_alpm() {
    policy="$1"
    for h in /sys/class/scsi_host/host*/link_power_management_policy; do
        [ -w "${h}" ] && echo "${policy}" > "${h}" 2>/dev/null || true
    done
}

if [ "${CMD}" = "on" ]; then
    # 1. CPU Performance Governor on all 4 threads of Intel Core i5-5200U
    for g in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
        [ -w "${g}" ] && echo performance > "${g}" 2>/dev/null || true
    done
    for epp in /sys/devices/system/cpu/cpu*/cpufreq/energy_performance_preference; do
        [ -w "${epp}" ] && echo performance > "${epp}" 2>/dev/null || true
    done

    # 2. Intel P-State Turbo Boost ON (2.7 GHz) + high minimum floor (70% ~ 1.9 GHz)
    [ -w /sys/devices/system/cpu/intel_pstate/no_turbo ]     && echo 0   > /sys/devices/system/cpu/intel_pstate/no_turbo     2>/dev/null || true
    [ -w /sys/devices/system/cpu/intel_pstate/min_perf_pct ] && echo 70  > /sys/devices/system/cpu/intel_pstate/min_perf_pct 2>/dev/null || true
    [ -w /sys/devices/system/cpu/intel_pstate/max_perf_pct ] && echo 100 > /sys/devices/system/cpu/intel_pstate/max_perf_pct 2>/dev/null || true

    # 3. Intel HD Graphics 5500 (Broadwell Gen8): raise min clock & lock boost/max to RP0 (900 MHz!)
    if [ -w /sys/class/drm/card0/gt_min_freq_mhz ]; then
        if [ ! -f "${GPU_ORIG}" ]; then
            cat /sys/class/drm/card0/gt_min_freq_mhz > "${GPU_ORIG}" 2>/dev/null || true
        fi
        TARGET_GPU=$(cat /sys/class/drm/card0/gt_RP0_freq_mhz 2>/dev/null || cat /sys/class/drm/card0/gt_max_freq_mhz 2>/dev/null || true)
        if [ -n "${TARGET_GPU}" ] && [ "${TARGET_GPU}" -gt 400 ] 2>/dev/null; then
            BOOST_MIN=$((TARGET_GPU * 75 / 100))
            echo "${BOOST_MIN}"  > /sys/class/drm/card0/gt_min_freq_mhz   2>/dev/null || true
            [ -w /sys/class/drm/card0/gt_boost_freq_mhz ] && echo "${TARGET_GPU}" > /sys/class/drm/card0/gt_boost_freq_mhz 2>/dev/null || true
            [ -w /sys/class/drm/card0/gt_max_freq_mhz ]   && echo "${TARGET_GPU}" > /sys/class/drm/card0/gt_max_freq_mhz   2>/dev/null || true
        fi
    fi

    # 4. SATA max performance + trim page cache for maximum free RAM
    set_sata_alpm "max_performance"
    sync 2>/dev/null || true
    echo 3 > /proc/sys/vm/drop_caches 2>/dev/null || true
    echo 10 > /proc/sys/vm/swappiness 2>/dev/null || true

    touch "${FLAG}" 2>/dev/null || true
    echo "ON|$(read_cpu_mhz)|$(read_cpu_gov)"
    exit 0
fi

if [ "${CMD}" = "off" ]; then
    # Restore Broadwell-U 15W battery-friendly idle clocks (500 MHz floor, deep C7/C8!)
    for g in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
        if [ -w "${g}" ]; then
            echo powersave > "${g}" 2>/dev/null || echo schedutil > "${g}" 2>/dev/null || true
        fi
    done
    for epp in /sys/devices/system/cpu/cpu*/cpufreq/energy_performance_preference; do
        [ -w "${epp}" ] && echo balance_performance > "${epp}" 2>/dev/null || true
    done
    [ -w /sys/devices/system/cpu/intel_pstate/min_perf_pct ] && echo 30 > /sys/devices/system/cpu/intel_pstate/min_perf_pct 2>/dev/null || true
    if [ -w /sys/class/drm/card0/gt_min_freq_mhz ] && [ -r "${GPU_ORIG}" ]; then
        ORIG_MHZ=$(cat "${GPU_ORIG}" 2>/dev/null || true)
        [ -n "${ORIG_MHZ}" ] && echo "${ORIG_MHZ}" > /sys/class/drm/card0/gt_min_freq_mhz 2>/dev/null || true
    fi
    set_sata_alpm "max_performance"
    echo 10 > /proc/sys/vm/swappiness 2>/dev/null || true
    rm -f "${FLAG}" 2>/dev/null || true
    echo "OFF|$(read_cpu_mhz)|$(read_cpu_gov)"
    exit 0
fi

if [ -f "${FLAG}" ]; then
    echo "ON|$(read_cpu_mhz)|$(read_cpu_gov)"
else
    echo "OFF|$(read_cpu_mhz)|$(read_cpu_gov)"
fi
