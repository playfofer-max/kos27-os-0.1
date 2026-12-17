#!/bin/sh
# Silent KOS27 v16.1 Launcher — HP ProBook 420 G2 Intel i915 + Safe Fallback + 0 Linux traces
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
mkdir -p "${XDG_RUNTIME_DIR}" /var/log
chmod 700 "${XDG_RUNTIME_DIR}"

dmesg -n 1 2>/dev/null || true
setterm -cursor off -blank 0 -powerdown 0 </dev/tty1 >/dev/tty1 2>/dev/null || true
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true

# Run disk auto-resize in background so it NEVER delays desktop startup!
(
  sleep 2
  /usr/local/bin/kos27-autoresize.sh >/var/log/kos27-resize.log 2>&1 || true
) &

# Initialize Audio, Webcam, VPN TUN, Wi-Fi and Bluetooth in background
(
  pulseaudio --start --exit-idle-time=-1 --disallow-exit --log-target=file:/var/log/kos27-pa.log 2>/dev/null || true
  sleep 0.5
  amixer -q sset Master unmute 80% 2>/dev/null || true
  amixer -q sset Speaker unmute 100% 2>/dev/null || true
  amixer -q sset Headphone unmute 100% 2>/dev/null || true
  amixer -q sset PCM unmute 100% 2>/dev/null || true
  amixer -q sset Capture cap 85% 2>/dev/null || true
  amixer -q sset 'Internal Mic Boost' 50% 2>/dev/null || true
  amixer -q sset 'Mic Boost' 50% 2>/dev/null || true
  modprobe uvcvideo 2>/dev/null || true
  modprobe tun 2>/dev/null || true
  rfkill unblock wifi 2>/dev/null || true
  rfkill unblock bluetooth 2>/dev/null || true
  bluetoothctl power on 2>/dev/null || true
) &

# Ensure Intel i915 DRM framebuffer is ready (unless user picked Safe Graphics / nomodeset)
if ! grep -qw nomodeset /proc/cmdline 2>/dev/null; then
    modprobe i915 2>/dev/null || true
fi

# Wait up to 6 seconds for /dev/fb0 to appear
i=0
while [ ! -e /dev/fb0 ] && [ "$i" -lt 60 ]; do
    sleep 0.1
    i=$((i + 1))
done

# If Intel GPU exists and not nomodeset, wait briefly for efifb/vesafb -> i915drmfb handoff
if ! grep -qw nomodeset /proc/cmdline 2>/dev/null && [ -d /sys/module/i915 ]; then
    j=0
    while [ "$j" -lt 30 ]; do
        FBNAME=$(cat /sys/class/graphics/fb0/name 2>/dev/null || true)
        case "${FBNAME}" in
            *drm*|*i915*|*intel*) break ;;
        esac
        sleep 0.1
        j=$((j + 1))
    done
fi

while true; do
    /usr/local/bin/kos27-shell
    sleep 0.5
done
