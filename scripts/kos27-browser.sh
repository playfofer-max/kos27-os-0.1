#!/bin/sh
# Seamlessly runs Chromium on Xorg (0 Linux desktop traces!) and returns straight to KOS27 when closed.
URL="${1:-https://www.youtube.com}"
export HOME=/var/lib/kos27
export XDG_RUNTIME_DIR=/tmp/runtime-kos27
mkdir -p "${XDG_RUNTIME_DIR}" /var/lib/kos27/browser_profile

xinit /usr/local/bin/kos27-xsession.sh "${URL}" -- :0 vt1 -nolisten tcp -keeptty >/dev/null 2>&1 || true

printf '\033[?25l\033[2J\033[H' >/dev/tty1 2>/dev/null || true
