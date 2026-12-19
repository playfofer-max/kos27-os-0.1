#!/bin/sh
# KOS27 v20.5 Seagate Momentus Thin 500GB (ST500LT012-1DG142, AF 4K, 5400 RPM) Optimizer
# Eliminates APM head-parking clicks/stutters, SATA LPM link drops, and 5400 RPM I/O stalls!
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin

# 1. Lock SATA AHCI Link Power Management to max_performance (prevents Broadwell + ST500LT012 COMRESET drops!)
for h in /sys/class/scsi_host/host*/link_power_management_policy; do
    [ -w "${h}" ] && echo max_performance > "${h}" 2>/dev/null || true
done

# Ensure BFQ I/O scheduler module is available for smooth 5400 RPM desktop responsiveness
modprobe bfq 2>/dev/null || true

# 2. Tune every non-removable rotational SATA HDD (e.g. Seagate ST500LT012 /dev/sda)
for bd in /sys/block/sd*; do
    [ -d "${bd}" ] || continue
    name=$(basename "${bd}")
    dev="/dev/${name}"
    [ -b "${dev}" ] || continue
    rot=$(cat "${bd}/queue/rotational" 2>/dev/null || echo 0)
    rem=$(cat "${bd}/removable" 2>/dev/null || echo 1)
    [ "${rot}" = "1" ] && [ "${rem}" = "0" ] || continue

    # A. I/O Scheduler: BFQ prevents background writes/browser from freezing KOS27 UI & audio!
    if [ -w "${bd}/queue/scheduler" ]; then
        avail=$(cat "${bd}/queue/scheduler" 2>/dev/null || true)
        case "${avail}" in
            *bfq*)         echo bfq         > "${bd}/queue/scheduler" 2>/dev/null || true ;;
            *mq-deadline*) echo mq-deadline > "${bd}/queue/scheduler" 2>/dev/null || true ;;
        esac
    fi

    # B. Sequential Read-Ahead (1024 KB) & Low-Latency Queue Depth (64) for 5400 RPM platter
    [ -w "${bd}/queue/read_ahead_kb" ] && echo 1024 > "${bd}/queue/read_ahead_kb" 2>/dev/null || true
    [ -w "${bd}/queue/nr_requests" ]   && echo 64   > "${bd}/queue/nr_requests"   2>/dev/null || true
    [ -w "${bd}/queue/add_random" ]    && echo 0    > "${bd}/queue/add_random"    2>/dev/null || true

    # C. Disable Seagate aggressive APM head parking (-B 254), keep spindle awake (-S 0),
    #    enable hardware write cache (-W 1) & read look-ahead (-A 1)!
    if command -v hdparm >/dev/null 2>&1; then
        hdparm -B 254 -S 0 -W 1 -A 1 "${dev}" >/dev/null 2>&1 || \
            hdparm -B 254 "${dev}" >/dev/null 2>&1 || true
    fi

    model=$(tr -d '\r\n' < "${bd}/device/model" 2>/dev/null | sed 's/  */ /g; s/^ //; s/ $//' || echo "HDD")
    echo "KOS27 HDD Tuned: ${dev} (${model}) -> sched=$(cat "${bd}/queue/scheduler" 2>/dev/null || echo '?'), ra=1024KB, APM=254, ALPM=max_performance"
done
exit 0
