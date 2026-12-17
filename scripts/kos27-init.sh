#!/bin/sh
# Silent KOS27 Runtime Launcher — Zero Linux traces on screen!
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/var/lib/kos27

# Disable TTY text cursor, kernel console prints, and blanking completely
dmesg -n 1 2>/dev/null || true
setterm -cursor off -blank 0 -powerdown 0 </dev/tty1 >/dev/tty1 2>/dev/null || true
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true

# Unmute ALSA Speakers & Headphones silently
(
  amixer -q sset Master unmute 80% 2>/dev/null || true
  amixer -q sset Speaker unmute 100% 2>/dev/null || true
  amixer -q sset Headphone unmute 100% 2>/dev/null || true
  amixer -q sset PCM unmute 100% 2>/dev/null || true
  rfkill unblock wifi 2>/dev/null || true
) &

# Wait briefly for /dev/fb0 if KMS driver (i915 Intel HD 5500 on HP ProBook 420 G2) is initializing
i=0
while [ ! -e /dev/fb0 ] && [ "$i" -lt 30 ]; do
    sleep 0.1
    i=$((i + 1))
done

# Run KOS27 Shell continuously as the sole full-screen interface
while true; do
    /usr/local/bin/kos27-shell
    sleep 0.5
done
