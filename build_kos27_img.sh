#!/usr/bin/env bash
set -euo pipefail

IMG_NAME="kos27-v16-probook-ru.img"
IMG_SIZE_MB=6700
SING_VER="1.10.7"
MNT=$(mktemp -d /mnt/kos27_build_XXXXXX)
APT_CACHE=$(mktemp -d /tmp/kos27_apt_XXXXXX)
HAPP_URL="https://github.com/Happ-proxy/happ-desktop/releases/latest/download/Happ.linux.x64.deb"
SING_TMP=$(mktemp -d /tmp/kos27_sing_XXXXXX)
HAPP_TMP=$(mktemp -d /tmp/kos27_happ_XXXXXX)

if [ "$(id -u)" -ne 0 ]; then
    echo "Запустите через sudo: sudo bash build_kos27_img.sh"
    exit 1
fi

echo "=== [1/7] Инструменты сборки ==="
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq debootstrap parted dosfstools e2fsprogs grub2-common grub-pc-bin grub-efi-amd64-bin curl tar

echo "=== [2/7] Создание образа KOS27 v20.5 (${IMG_SIZE_MB} МБ, авто-расширение до 500 ГБ / 2 ТБ!) ==="
rm -f "${IMG_NAME}"
truncate -s "${IMG_SIZE_MB}M" "${IMG_NAME}"
parted -s "${IMG_NAME}" mklabel msdos
parted -s "${IMG_NAME}" mkpart primary fat32 2MiB 100MiB
parted -s "${IMG_NAME}" set 1 boot on
parted -s "${IMG_NAME}" mkpart primary ext4 100MiB 100%

LOOP=$(losetup -fP --show "${IMG_NAME}")
cleanup() {
    set +e
    umount -lf "${MNT}/var/cache/apt/archives" "${MNT}/dev/pts" "${MNT}/dev" "${MNT}/proc" "${MNT}/sys" "${MNT}/boot/efi" "${MNT}" 2>/dev/null || true
    losetup -d "${LOOP}" 2>/dev/null || true
    rm -rf "${APT_CACHE}" "${SING_TMP}" "${HAPP_TMP}" "${MNT}" 2>/dev/null || true
}
trap cleanup EXIT

mkfs.vfat -F 32 -n "KOS27_EFI" "${LOOP}p1"
mkfs.ext4 -q -F -m 1 -L "KOS27_ROOT" "${LOOP}p2"

mkdir -p "${MNT}" "${APT_CACHE}/partial"
mount "${LOOP}p2" "${MNT}"
mkdir -p "${MNT}/boot/efi"
mount "${LOOP}p1" "${MNT}/boot/efi"

echo "=== [3/7] Базовая система + 3D драйверы Intel HD 5500 (OpenGL/Vulkan/VA-API 64+32) + Wine + Java + Steam ==="
debootstrap --arch=amd64 --variant=minbase \
    --components=main,contrib,non-free,non-free-firmware \
    bookworm "${MNT}" http://deb.debian.org/debian

cat > "${MNT}/etc/apt/sources.list" << 'EOF'
deb http://deb.debian.org/debian bookworm main contrib non-free non-free-firmware
deb http://deb.debian.org/debian bookworm-updates main contrib non-free non-free-firmware
deb http://security.debian.org/debian-security bookworm-security main contrib non-free non-free-firmware
EOF

mkdir -p "${MNT}/var/cache/apt/archives"
mount --bind "${APT_CACHE}" "${MNT}/var/cache/apt/archives"
mount --bind /dev           "${MNT}/dev"
mount --bind /dev/pts       "${MNT}/dev/pts"
mount --bind /proc          "${MNT}/proc"
mount --bind /sys           "${MNT}/sys"

chroot "${MNT}" /bin/bash -e << 'CHROOT_EOF'
export DEBIAN_FRONTEND=noninteractive
dpkg --add-architecture i386
apt-get update -qq

# Core OS, hardware firmware, 3D Mesa OpenGL 4.6 + Vulkan + VA-API (64-bit & 32-bit), Audio 64+32
apt-get install -y -qq --no-install-recommends \
    linux-image-amd64 systemd-sysv dbus udev \
    cloud-guest-utils parted dosfstools e2fsprogs ntfs-3g exfatprogs rsync hdparm smartmontools \
    grub2-common grub-pc-bin grub-efi-amd64-bin \
    network-manager wpasupplicant rfkill pciutils iproute2 \
    bluez pulseaudio pulseaudio-module-bluetooth pulseaudio-utils alsa-utils \
    libasound2-plugins libasound2-plugins:i386 libpulse0:i386 \
    firmware-misc-nonfree firmware-iwlwifi firmware-realtek firmware-brcm80211 firmware-atheros \
    xserver-xorg-core xserver-xorg-input-libinput xserver-xorg-video-fbdev \
    xinit openbox x11-xkb-utils x11-xserver-utils x11-utils xcvt xauth fonts-dejavu-core \
    libgl1-mesa-dri libglx-mesa0 libgl1 libegl-mesa0 libgbm1 \
    libgl1-mesa-dri:i386 libglx-mesa0:i386 libgl1:i386 \
    mesa-vulkan-drivers mesa-vulkan-drivers:i386 vulkan-tools mesa-utils fbset \
    i965-va-driver intel-media-va-driver libva-drm2 libva-x11-2 \
    chromium chromium-l10n mpv \
    wine wine64 wine32 libfreetype6:i386 libgnutls30:i386 \
    openjdk-17-jre \
    p7zip-full unrar-free unzip zip bzip2 xz-utils zstd lz4 cabextract \
    libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 libxcb-randr0 libxcb-render-util0 \
    libxcb-shape0 libxcb-xinerama0 libxcb-xkb1 libxkbcommon-x11-0 libfontconfig1 libdbus-1-3 libegl1 libopengl0 libnss3 \
    cups cups-client cups-filters ghostscript libcups2 libcupsimage2 libcups2:i386 libcupsimage2:i386 \
    printer-driver-gutenprint sane-utils usbutils \
    python3 python3-pil curl ca-certificates wmctrl xclip procps locales gcc libc6-dev libx11-dev libxext-dev

# Non-free RAR5 archivers (fallback to unrar-free if unavailable) + Steam installer
apt-get install -y -qq --no-install-recommends unrar p7zip-rar || true
# Steam installer (Debian Bookworm contrib — runs under non-root kosuser)
apt-get install -y -qq --no-install-recommends steam-installer || true
# Intel Core i5-5200U (Broadwell-U) CPU microcode & official Intel thermal daemon
apt-get install -y -qq --no-install-recommends intel-microcode thermald || true

# Generate Russian UTF-8 locale so Chromium, Wine, Java, Steam & mpv handle Cyrillic cleanly!
sed -i 's/^# *ru_RU.UTF-8/ru_RU.UTF-8/' /etc/locale.gen && locale-gen >/dev/null 2>&1 || true

# Create dedicated non-root gaming user for Steam with direct 3D GPU & Audio group access
if ! id -u kosuser >/dev/null 2>&1; then
    useradd -m -s /bin/bash -G video,render,audio,input,plugdev,netdev kosuser || useradd -m -s /bin/bash -G video,audio,input,plugdev,netdev kosuser
fi
mkdir -p /home/kosuser
chown -R kosuser:kosuser /home/kosuser

# Preload Intel i915 3D GPU and USB storage drivers right inside initramfs!
cat >> /etc/initramfs-tools/modules << 'MODS_EOF'
i915
drm_kms_helper
usbhid
hid_generic
ehci_pci
xhci_pci
usb_storage
uas
ahci
libahci
sd_mod
ata_piix
ata_generic
nvme
fuse
bfq
usblp
MODS_EOF
mkdir -p /etc/initramfs-tools/conf.d
cat > /etc/initramfs-tools/conf.d/kos27-fastboot.conf << 'FB_EOF'
COMPRESS=lz4
FB_EOF
update-initramfs -u -k all
rm -rf /var/lib/apt/lists/*
CHROOT_EOF

echo "=== [4/7] Установка VPN: sing-box v${SING_VER} + официальный Happ Desktop (Happ.linux.x64.deb) ==="
curl -fsSL --connect-timeout 15 --max-time 180 --retry 3 --retry-delay 3 "https://github.com/SagerNet/sing-box/releases/download/v${SING_VER}/sing-box-${SING_VER}-linux-amd64.tar.gz" -o "${SING_TMP}/sing-box.tar.gz"
if curl -fsSL --connect-timeout 15 --max-time 30 "https://github.com/SagerNet/sing-box/releases/download/v${SING_VER}/checksums.txt" -o "${SING_TMP}/checksums.txt" 2>/dev/null; then
    EXP_SHA=$(awk -v f="sing-box-${SING_VER}-linux-amd64.tar.gz" '$2==f {print $1; exit}' "${SING_TMP}/checksums.txt")
    if [ -n "${EXP_SHA}" ]; then echo "${EXP_SHA}  ${SING_TMP}/sing-box.tar.gz" | sha256sum -c -; fi
fi
tar -xzf "${SING_TMP}/sing-box.tar.gz" -C "${SING_TMP}"
test -s "${SING_TMP}/sing-box-${SING_VER}-linux-amd64/sing-box"
head -c 4 "${SING_TMP}/sing-box-${SING_VER}-linux-amd64/sing-box" | grep -q "ELF"
cp "${SING_TMP}/sing-box-${SING_VER}-linux-amd64/sing-box" "${MNT}/usr/local/bin/sing-box"
chmod +x "${MNT}/usr/local/bin/sing-box"
chroot "${MNT}" /usr/local/bin/sing-box version >/dev/null
rm -rf "${SING_TMP}"

curl -fsSL --connect-timeout 15 --max-time 240 --retry 3 --retry-delay 3 "${HAPP_URL}" -o "${HAPP_TMP}/Happ.linux.x64.deb"
dpkg-deb --info "${HAPP_TMP}/Happ.linux.x64.deb" >/dev/null && dpkg-deb --contents "${HAPP_TMP}/Happ.linux.x64.deb" >/dev/null
cp "${HAPP_TMP}/Happ.linux.x64.deb" "${MNT}/tmp/Happ.linux.x64.deb"
rm -rf "${HAPP_TMP}"
chroot "${MNT}" /bin/bash -e << 'HAPP_EOF'
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
if ! apt-get install -y -qq --no-install-recommends /tmp/Happ.linux.x64.deb; then
    dpkg -i /tmp/Happ.linux.x64.deb || true
    apt-get install -f -y -qq --no-install-recommends
fi
rm -f /tmp/Happ.linux.x64.deb
rm -rf /var/lib/apt/lists/*

# Discover exact installed Happ Desktop executable and create stable symlink /usr/local/bin/happ-desktop-bin
HBIN=""
for cand in /usr/bin/Happ /usr/bin/happ /opt/happ/Happ /opt/happ/happ /opt/Happ/Happ /opt/happ/bin/Happ /opt/happ/bin/happ; do
    if [ -x "${cand}" ]; then
        HBIN="${cand}"
        break
    fi
done
if [ -z "${HBIN}" ]; then
    for df in /usr/share/applications/*happ*.desktop /usr/share/applications/*Happ*.desktop; do
        [ -r "${df}" ] || continue
        EX=$(awk -F= '/^Exec=/{print $2; exit}' "${df}" | awk '{print $1}' | tr -d '"')
        if [ -n "${EX}" ] && [ -x "${EX}" ]; then
            HBIN="${EX}"
            break
        fi
    done
fi
if [ -n "${HBIN}" ]; then
    ln -sfn "${HBIN}" /usr/local/bin/happ-desktop-bin
    echo "Happ Desktop установлен: ${HBIN}"
else
    echo "ВНИМАНИЕ: пакет Happ установлен, бинарник будет искаться при запуске."
fi
# Enable happd TUN daemon if shipped by the official .deb package
if [ -f /etc/systemd/system/happd.service ] || [ -f /lib/systemd/system/happd.service ] || [ -f /usr/lib/systemd/system/happd.service ]; then
    systemctl enable happd.service >/dev/null 2>&1 || true
fi
HAPP_EOF

echo "=== [5/7] Сборка оболочки KOS27 v20.5 (3D Intel HD 5500 + Steam + Wine + Java/TLauncher) ==="
mkdir -p "${MNT}/usr/share/kos27/sounds" "${MNT}/var/lib/kos27/drive_c/Zagruzki" "${MNT}/var/lib/kos27/drive_c/Rabochiy_stol" "${MNT}/tmp/kos_src"
ln -sfn /var/lib/kos27/drive_c/Zagruzki "${MNT}/home/kosuser/Downloads"
chmod 755 "${MNT}/var/lib/kos27" "${MNT}/var/lib/kos27/drive_c"
chroot "${MNT}" sh -c "chgrp kosuser /var/lib/kos27/drive_c/Zagruzki && chmod 2775 /var/lib/kos27/drive_c/Zagruzki" || true
cp src/*.c src/*.h "${MNT}/tmp/kos_src/"
cp assets/sounds/*.wav assets/sounds/*.m4a "${MNT}/usr/share/kos27/sounds/"
mkdir -p "${MNT}/usr/share/kos27/wallpapers"
if [ -f assets/wallpapers/wp_sky_flag.jpg ]; then
    cp assets/wallpapers/wp_sky_flag.jpg "${MNT}/usr/share/kos27/wallpapers/wp_sky_flag.jpg"
    chroot "${MNT}" python3 -c "from PIL import Image; im=Image.open('/usr/share/kos27/wallpapers/wp_sky_flag.jpg').convert('RGB').resize((1600,900), Image.Resampling.LANCZOS); im.save('/usr/share/kos27/wallpapers/wp_sky_flag.bmp', format='BMP')" || true
fi
cp scripts/kos27-init.sh         "${MNT}/usr/local/bin/kos27-init.sh"
cp scripts/kos27-audio-init.sh   "${MNT}/usr/local/bin/kos27-audio-init.sh"
cp scripts/kos27-xorg-prep.sh    "${MNT}/usr/local/bin/kos27-xorg-prep.sh"
cp scripts/kos27-display.sh      "${MNT}/usr/local/bin/kos27-display.sh"
cp scripts/kos27-vpn.py          "${MNT}/usr/local/bin/kos27-vpn.py"
cp scripts/kos27-browser.sh      "${MNT}/usr/local/bin/kos27-browser.sh"
cp scripts/kos27-xsession.sh     "${MNT}/usr/local/bin/kos27-xsession.sh"
cp scripts/kos27-autoresize.sh   "${MNT}/usr/local/bin/kos27-autoresize.sh"
cp scripts/kos27-disks.sh        "${MNT}/usr/local/bin/kos27-disks.sh"
cp scripts/kos27-install-disk.sh "${MNT}/usr/local/bin/kos27-install-disk.sh"
cp scripts/kos27-video.sh        "${MNT}/usr/local/bin/kos27-video.sh"
cp scripts/kos27-3dtest.sh       "${MNT}/usr/local/bin/kos27-3dtest.sh"
cp scripts/kos27-wine.sh         "${MNT}/usr/local/bin/kos27-wine.sh"
cp scripts/kos27-java.sh         "${MNT}/usr/local/bin/kos27-java.sh"
cp scripts/kos27-steam.sh        "${MNT}/usr/local/bin/kos27-steam.sh"
cp scripts/kos27-gameboost.sh    "${MNT}/usr/local/bin/kos27-gameboost.sh"
cp scripts/kos27-archive.sh      "${MNT}/usr/local/bin/kos27-archive.sh"
cp scripts/kos27-img2rgb.py      "${MNT}/usr/local/bin/kos27-img2rgb.py"
cp scripts/kos27-file2txt.py     "${MNT}/usr/local/bin/kos27-file2txt.py"
cp scripts/kos27-check.sh        "${MNT}/usr/local/bin/kos27-check.sh"
cp scripts/kos27-desktop-x11.sh  "${MNT}/usr/local/bin/kos27-desktop-x11.sh"
cp scripts/kos27-xapp.sh         "${MNT}/usr/local/bin/kos27-xapp.sh"
cp scripts/kos27-av.py           "${MNT}/usr/local/bin/kos27-av.py"
cp scripts/kos27-hdd-tune.sh     "${MNT}/usr/local/bin/kos27-hdd-tune.sh"
cp scripts/kos27-happ.sh         "${MNT}/usr/local/bin/kos27-happ.sh"
cp scripts/kos27-office.py       "${MNT}/usr/local/bin/kos27-office.py"
cp scripts/kos27-printer.sh      "${MNT}/usr/local/bin/kos27-printer.sh"
cp scripts/kos27-render-print.py "${MNT}/usr/local/bin/kos27-render-print.py"
cp scripts/kos27-pkg.sh          "${MNT}/usr/local/bin/kos27-pkg.sh"
chmod +x "${MNT}/usr/local/bin/"kos27-*

# Optional Panasonic KX-MB1500 (mccgdi) driver bake-in (uses local assets/drivers/ or best-effort official download; NEVER fails build!)
mkdir -p "${MNT}/usr/share/kos27/drivers"
if [ -d assets/drivers ]; then
    cp -f assets/drivers/* "${MNT}/usr/share/kos27/drivers/" 2>/dev/null || true
fi
if ! ls "${MNT}/usr/share/kos27/drivers/"mccgdi*.tar.gz >/dev/null 2>&1; then
    curl -fsSL --max-time 25 --retry 2 \
        "https://psn-web.net/cs/im/kx-mb1500/driver/mccgdi-2.0.10-x86_64.tar.gz" \
        -o "${MNT}/usr/share/kos27/drivers/mccgdi-2.0.10-x86_64.tar.gz" 2>/dev/null || \
        rm -f "${MNT}/usr/share/kos27/drivers/mccgdi-2.0.10-x86_64.tar.gz"
fi
chroot "${MNT}" /bin/bash -c '
    systemctl enable cups.service >/dev/null 2>&1 || true
    /usr/local/bin/kos27-printer.sh install-driver auto >/dev/null 2>&1 || true
' || true

chroot "${MNT}" /bin/bash -e << 'CHROOT_EOF'
gcc -O3 -march=broadwell -mtune=broadwell -flto -fno-plt -fomit-frame-pointer -Wl,-O1,--as-needed -Wall -Wextra -Werror -pthread -I/tmp/kos_src /tmp/kos_src/kos27_shell.c -lX11 -lXext -o /usr/local/bin/kos27-shell
chmod +x /usr/local/bin/kos27-shell
rm -rf /tmp/kos_src
apt-get purge -y -qq gcc libc6-dev libx11-dev libxext-dev && apt-get autoremove -y -qq
CHROOT_EOF

echo "=== [6/7] Тихий автозапуск KOS27 (0 следов Linux + RAM-кэш + 3D Xorg) ==="
ROOT_UUID=$(blkid -s UUID -o value "${LOOP}p2")
EFI_UUID=$(blkid -s UUID -o value "${LOOP}p1")
cat > "${MNT}/etc/fstab" << EOF
UUID=${ROOT_UUID} / ext4 noatime,nodiratime,commit=30,data=ordered,errors=remount-ro 0 1
UUID=${EFI_UUID} /boot/efi vfat noatime,umask=0077 0 2
tmpfs /tmp tmpfs defaults,nosuid,nodev,size=512M 0 0
tmpfs /var/log tmpfs defaults,nosuid,nodev,noexec,size=64M 0 0
EOF
echo "kos27" > "${MNT}/etc/hostname"
cat > "${MNT}/etc/hosts" << 'EOF'
127.0.0.1 localhost
127.0.1.1 kos27
::1       localhost ip6-localhost ip6-loopback
EOF

# OS-level speed tuning: RAM-only logs, fewer USB writes, disable useless Debian background timers
mkdir -p "${MNT}/etc/systemd/journald.conf.d" "${MNT}/etc/systemd/system.conf.d" "${MNT}/etc/systemd/logind.conf.d" "${MNT}/etc/sysctl.d"
cat > "${MNT}/etc/systemd/logind.conf.d/kos27.conf" << 'EOF'
[Login]
HandlePowerKey=ignore
NAutoVTs=2
EOF
cat > "${MNT}/etc/systemd/system.conf.d/kos27-fast-shutdown.conf" << 'EOF'
[Manager]
DefaultTimeoutStopSec=4s
EOF
cat > "${MNT}/etc/systemd/journald.conf.d/kos27.conf" << 'EOF'
[Journal]
Storage=volatile
RuntimeMaxUse=16M
EOF

cat > "${MNT}/etc/sysctl.d/99-kos27.conf" << 'EOF'
kernel.nmi_watchdog=0
kernel.unprivileged_userns_clone=1
vm.laptop_mode=5
vm.swappiness=10
vm.vfs_cache_pressure=50
vm.dirty_writeback_centisecs=1500
vm.dirty_background_ratio=5
vm.dirty_ratio=20
EOF

# Automatic Seagate ST500LT012 (AF 4K, 5400 RPM) udev & S3 sleep/resume rules (re-applies APM=254 + BFQ on wake!)
mkdir -p "${MNT}/etc/udev/rules.d" "${MNT}/lib/systemd/system-sleep"
cat > "${MNT}/etc/udev/rules.d/69-kos27-hdd.rules" << 'EOF'
ACTION=="add|change", KERNEL=="sd[a-z]", ATTR{queue/rotational}=="1", ATTR{removable}=="0", ATTR{queue/scheduler}="bfq", ATTR{queue/read_ahead_kb}="1024", ATTR{queue/nr_requests}="64", RUN+="/usr/local/bin/kos27-hdd-tune.sh"
EOF
cat > "${MNT}/etc/udev/rules.d/70-kos27-printer.rules" << 'EOF'
ACTION=="add", SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="04da", RUN+="/usr/local/bin/kos27-printer.sh auto-setup"
EOF
cat > "${MNT}/lib/systemd/system-sleep/kos27-hdd-resume" << 'EOF'
#!/bin/sh
if [ "$1" = "post" ]; then
    /usr/local/bin/kos27-hdd-tune.sh >/var/log/kos27-hdd.log 2>&1 || true
fi
exit 0
EOF
chmod +x "${MNT}/lib/systemd/system-sleep/kos27-hdd-resume"

for svc in apt-daily.timer apt-daily-upgrade.timer e2scrub_all.timer e2scrub_reap.service dpkg-db-backup.timer man-db.timer systemd-networkd-wait-online.service NetworkManager-wait-online.service systemd-udev-settle.service cups-browsed.service; do
    ln -sf /dev/null "${MNT}/etc/systemd/system/${svc}"
done

rm -f "${MNT}/etc/systemd/system/getty.target.wants/getty@tty1.service"
ln -sf /dev/null "${MNT}/etc/systemd/system/getty@tty1.service"
cat > "${MNT}/etc/systemd/system/kos27.service" << 'EOF'
[Unit]
Description=KOS27 Home Desktop
After=local-fs.target
Wants=dbus.service NetworkManager.service bluetooth.service cups.service
Conflicts=getty@tty1.service

[Service]
Type=simple
ExecStart=/usr/local/bin/kos27-init.sh
StandardInput=tty
StandardOutput=append:/var/log/kos27.log
StandardError=append:/var/log/kos27.log
TTYPath=/dev/tty1
TTYReset=yes
TTYVHangup=yes
Restart=on-failure
RestartSec=1

[Install]
WantedBy=multi-user.target
EOF
ln -sf /etc/systemd/system/kos27.service "${MNT}/etc/systemd/system/multi-user.target.wants/kos27.service"

echo "=== [7/7] Установка загрузчика GRUB (Legacy BIOS + UEFI + Intel 3D / Safe Graphics) ==="
VMLINUZ=$(basename "$(ls "${MNT}"/boot/vmlinuz-* | sort -V | tail -n 1)")
INITRD=$(basename "$(ls "${MNT}"/boot/initrd.img-* | sort -V | tail -n 1)")

mkdir -p "${MNT}/boot/grub"
cat > "${MNT}/boot/grub/grub.cfg" << EOF
set timeout=1
set default=0
insmod part_msdos
insmod ext2
insmod fat
insmod search_fs_uuid

menuentry "KOS27 v20.5 (HP ProBook - Intel HD 5500 3D Graphics)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    if [ "\$grub_platform" = "efi" ]; then
        insmod efi_gop
        insmod efi_uga
        set gfxpayload=keep
    else
        set gfxpayload=text
    fi
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait quiet loglevel=0 rd.udev.log_level=0 udev.log_priority=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false i915.modeset=1 i915.fastboot=1 i915.enable_psr=0 i915.enable_fbc=0 intel_pstate=active ahci.mobile_lpm_policy=1 nowatchdog
    initrd /boot/${INITRD}
}

menuentry "KOS27 v20.5 (External HDMI / VGA High-Res - Full HD / 2K / 4K)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    if [ "\$grub_platform" = "efi" ]; then
        insmod efi_gop
        insmod efi_uga
        set gfxpayload=keep
    else
        set gfxpayload=text
    fi
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait quiet loglevel=0 rd.udev.log_level=0 udev.log_priority=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false video=eDP-1:d i915.modeset=1 i915.fastboot=1 i915.enable_psr=0 i915.enable_fbc=0 intel_pstate=active ahci.mobile_lpm_policy=1 nowatchdog
    initrd /boot/${INITRD}
}

menuentry "KOS27 v20.5 (Safe Graphics / VESA-UEFI 2D)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    insmod all_video
    set gfxpayload=1024x768x32,1024x768,auto
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait nomodeset ahci.mobile_lpm_policy=1 nowatchdog libata.force=noncq quiet loglevel=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false
    initrd /boot/${INITRD}
}
EOF

grub-install --target=i386-pc --boot-directory="${MNT}/boot" --recheck --force "${LOOP}"
grub-install --target=x86_64-efi --boot-directory="${MNT}/boot" --efi-directory="${MNT}/boot/efi" --bootloader-id=KOS27 --removable --no-nvram

mkdir -p "${MNT}/boot/efi/EFI/BOOT" "${MNT}/boot/efi/EFI/KOS27"
for efi_cfg in "${MNT}/boot/efi/EFI/BOOT/grub.cfg" "${MNT}/boot/efi/EFI/KOS27/grub.cfg"; do
    cat > "${efi_cfg}" << EOF
search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
set prefix=(\$root)/boot/grub
configfile (\$root)/boot/grub/grub.cfg
EOF
done

# Free apt cache immediately so GitHub Actions runner has extra disk space for zipping!
umount -lf "${MNT}/var/cache/apt/archives" 2>/dev/null || true
rm -rf "${APT_CACHE}" 2>/dev/null || true

sync
df -h "${MNT}" || true
ls -lh "${IMG_NAME}"
echo "ГОТОВО! Образ ${IMG_NAME} (v20.5 Ultra-Low-Power + BSOD + 3D + HDMI/VGA) успешно собран!"
