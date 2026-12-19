#!/bin/sh
# Fast-Boot Silent KOS27 v20.5 Launcher — Instant Splash + Parallel Init + Live X11 Desktop
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
export PULSE_RUNTIME_PATH=/tmp/runtime-kos27/pulse
mkdir -p "${XDG_RUNTIME_DIR}" /var/log /tmp/kos27_sounds
chmod 700 "${XDG_RUNTIME_DIR}"
rm -f /tmp/kos27_power_exit /tmp/kos27_x11_started /tmp/kos27_splash_shown 2>/dev/null || true

dmesg -n 1 2>/dev/null || true
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
setterm -cursor off -blank 0 -powerdown 0 </dev/tty1 >/dev/tty1 2>/dev/null || true

# 1. Load non-display drivers, HDD tuning & RAM sound cache IN PARALLEL (zero black-screen delay!)
(
  for mod in ahci libahci sd_mod ata_piix ata_generic nvme fuse ntfs3 bfq usblp uvcvideo tun; do
      modprobe "${mod}" 2>/dev/null || true
  done
  /usr/local/bin/kos27-hdd-tune.sh >/var/log/kos27-hdd.log 2>&1 || true
) &

(
  cp -f /usr/share/kos27/sounds/*.wav /tmp/kos27_sounds/ 2>/dev/null || true
  cp -f /usr/share/kos27/sounds/setup_music.m4a /tmp/kos27_sounds/setup_music.m4a 2>/dev/null || true
) &

# Initialize Audio + ZRAM in parallel
(
  /usr/local/bin/kos27-audio-init.sh >/var/log/kos27-audio.log 2>&1 || true
  rfkill unblock wifi 2>/dev/null || true
  rfkill unblock bluetooth 2>/dev/null || true

  if [ ! -e /dev/zram0 ] || ! grep -q zram0 /proc/swaps 2>/dev/null; then
      modprobe zram num_devices=1 2>/dev/null || true
      if [ -w /sys/block/zram0/disksize ]; then
          MEM_KB=$(awk '/^MemTotal:/{print $2; exit}' /proc/meminfo 2>/dev/null || echo 0)
          Z_BYTES=$(( (MEM_KB * 35 / 100) * 1024 ))
          if [ "${Z_BYTES}" -gt 268435456 ] 2>/dev/null; then
              echo zstd > /sys/block/zram0/comp_algorithm 2>/dev/null || echo lz4 > /sys/block/zram0/comp_algorithm 2>/dev/null || true
              echo "${Z_BYTES}" > /sys/block/zram0/disksize 2>/dev/null || true
              mkswap /dev/zram0 >/dev/null 2>&1 && swapon -p 100 /dev/zram0 >/dev/null 2>&1 || true
          fi
      fi
  fi
) &

( sleep 4; bluetoothctl power on 2>/dev/null || true ) &

# Defer USB auto-resize AND Broadwell powersave until AFTER first-time Setup finishes!
(
  while [ ! -f /var/lib/kos27/config.ini ]; do
      sleep 5
  done
  sleep 8
  for g in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do
      [ -w "${g}" ] && echo powersave > "${g}" 2>/dev/null || true
  done
  for epp in /sys/devices/system/cpu/cpu*/cpufreq/energy_performance_preference; do
      [ -w "${epp}" ] && echo balance_performance > "${epp}" 2>/dev/null || true
  done
  [ -w /sys/devices/system/cpu/intel_pstate/min_perf_pct ] && echo 30 > /sys/devices/system/cpu/intel_pstate/min_perf_pct 2>/dev/null || true
  /usr/local/bin/kos27-autoresize.sh >/var/log/kos27-resize.log 2>&1 || true
) &

# 2. Ensure Intel i915 DRM framebuffer is ready as fast as possible (usually already up from initramfs!)
if ! grep -qw nomodeset /proc/cmdline 2>/dev/null && [ ! -d /sys/module/i915 ]; then
    modprobe i915 2>/dev/null || true
fi

if [ ! -e /dev/fb0 ]; then
    i=0
    while [ ! -e /dev/fb0 ] && [ "$i" -lt 80 ]; do
        sleep 0.05
        i=$((i + 1))
    done
fi

if ! grep -qw nomodeset /proc/cmdline 2>/dev/null && [ -d /sys/module/i915 ]; then
    j=0
    while [ "$j" -lt 40 ]; do
        FBNAME=$(cat /sys/class/graphics/fb0/name 2>/dev/null || true)
        case "${FBNAME}" in
            *drm*|*i915*|*intel*) break ;;
        esac
        sleep 0.05
        j=$((j + 1))
    done
fi

# 3. Apply saved DRM mode BEFORE splash (prevents flicker) and prep Xorg atomically in parallel!
[ -r /var/lib/kos27/display.conf ] && /usr/local/bin/kos27-display.sh apply-drm >/dev/null 2>&1 || true
/usr/local/bin/kos27-xorg-prep.sh 2>/dev/null &
XORG_PREP_PID=$!

# 4. INSTANT SPLASH on /dev/fb0 right now (eliminates black screen while systemd/audio/Xorg prep finishes!)
if [ -f /var/lib/kos27/config.ini ] && [ -e /dev/fb0 ]; then
    /usr/local/bin/kos27-shell --boot-splash >/dev/null 2>&1 || true
    touch /tmp/kos27_splash_shown 2>/dev/null || true
fi
wait "${XORG_PREP_PID}" 2>/dev/null || true

X11_FAILS=0
while true; do
    if [ ! -f /var/lib/kos27/config.ini ]; then
        /usr/local/bin/kos27-shell
        RC=$?
        [ "${RC}" -eq 42 ] && break
        [ -f /tmp/kos27_power_exit ] && break
    fi

    if [ "${X11_FAILS}" -lt 3 ]; then
        rm -f /tmp/kos27_x11_started 2>/dev/null || true
        [ -f /etc/X11/xorg.conf.d/20-kos27-gpu.conf ] || /usr/local/bin/kos27-xorg-prep.sh 2>/dev/null || true
        T0=$(date +%s 2>/dev/null || echo 0)
        xinit /usr/local/bin/kos27-desktop-x11.sh -- :0 vt1 -nolisten tcp -keeptty >/var/log/kos27-xorg.log 2>&1
        [ -f /tmp/kos27_power_exit ] && break
        T1=$(date +%s 2>/dev/null || echo 0)
        if [ ! -f /tmp/kos27_x11_started ] || [ "$((T1 - T0))" -lt 6 ]; then
            X11_FAILS=$((X11_FAILS + 1))
        else
            X11_FAILS=0
        fi
    fi

    if [ ! -f /tmp/kos27_x11_started ] || [ "${X11_FAILS}" -ge 3 ]; then
        /usr/local/bin/kos27-shell --no-splash
        RC=$?
        [ "${RC}" -eq 42 ] && break
        [ -f /tmp/kos27_power_exit ] && break
    fi
    sleep 0.4
done
