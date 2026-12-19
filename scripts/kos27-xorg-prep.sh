#!/bin/sh
mkdir -p /etc/X11/xorg.conf.d
if [ -e /dev/dri/card0 ] && ! grep -qw nomodeset /proc/cmdline 2>/dev/null; then
    chmod 666 /dev/dri/card* /dev/dri/renderD* 2>/dev/null || true
    TMPF=$(mktemp /etc/X11/xorg.conf.d/.20-kos27-gpu.XXXXXX)
    cat > "${TMPF}" << 'EOF'
Section "Device"
    Identifier "IntelHD5500"
    Driver "modesetting"
    Option "AccelMethod" "glamor"
    Option "DRI" "3"
EndSection
EOF
    mv -f "${TMPF}" /etc/X11/xorg.conf.d/20-kos27-gpu.conf
else
    rm -f /etc/X11/xorg.conf.d/20-kos27-gpu.conf
fi
