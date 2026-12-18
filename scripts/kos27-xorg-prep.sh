#!/bin/sh
# Auto-configures Xorg 3D hardware acceleration (Intel HD 5500 modesetting + glamor + DRI3)
# Falls back cleanly to fbdev when booted in Safe Graphics (nomodeset) mode.
mkdir -p /etc/X11/xorg.conf.d
if [ -e /dev/dri/card0 ] && ! grep -qw nomodeset /proc/cmdline 2>/dev/null; then
    chmod 666 /dev/dri/card* /dev/dri/renderD* 2>/dev/null || true
    cat > /etc/X11/xorg.conf.d/20-kos27-gpu.conf << 'EOF'
Section "Device"
    Identifier "IntelHD5500"
    Driver "modesetting"
    Option "AccelMethod" "glamor"
    Option "DRI" "3"
    Option "TearFree" "true"
EndSection
EOF
else
    rm -f /etc/X11/xorg.conf.d/20-kos27-gpu.conf
fi
