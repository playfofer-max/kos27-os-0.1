#!/bin/sh
# Silent KOS27 v15.0 Launcher — Zero Linux traces, Bluetooth + Audio + Webcam + Mic + Wi-Fi + VPN Ready
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
mkdir -p "${XDG_RUNTIME_DIR}"
chmod 700 "${XDG_RUNTIME_DIR}"

dmesg -n 1 2>/dev/null || true
# Auto-expand KOS27 partition to full disk size (up to 500 GB / 2 TB!)
/usr/local/bin/kos27-autoresize.sh >/dev/null 2>&1 || true
setterm -cursor off -blank 0 -powerdown 0 </dev/tty1 >/dev/tty1 2>/dev/null || true
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true

(
  pulseaudio --start --exit-idle-time=-1 --disallow-exit 2>/dev/null || true
  sleep 0.4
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

i=0
while [ ! -e /dev/fb0 ] && [ "$i" -lt 30 ]; do
    sleep 0.1
    i=$((i + 1))
done

while true; do
    /usr/local/bin/kos27-shell
    sleep 0.5
done
