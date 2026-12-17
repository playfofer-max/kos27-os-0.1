#!/bin/sh
# Smooth fullscreen video playback via mpv (press q or Esc to return immediately to KOS27!)
FILE="${1:-}"
[ -f "${FILE}" ] || exit 0
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
xinit /usr/bin/mpv --fs --really-quiet "${FILE}" -- :0 vt1 -nolisten tcp -keeptty >/dev/null 2>&1 || true
printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
