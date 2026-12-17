#!/usr/bin/env bash
# ==============================================================================
# KOS27 v13.0 Image Builder for HP ProBook 420 G2 (Native Wi-Fi + Zero Linux UI)
# Builds a 100% silent bootable Legacy MBR + UEFI image ready for Rufus!
# ==============================================================================
set -euo pipefail

IMG_NAME="kos27-v13-probook-ru.img"
IMG_SIZE_MB=1600
MNT="/mnt/kos27_build"

if [ "$(id -u)" -ne 0 ]; then
    echo "Запустите скрипт через sudo: sudo bash build_kos27_img.sh"
    exit 1
fi

echo "=== [1/6] Установка инструментов сборки ==="
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq debootstrap parted dosfstools e2fsprogs grub-pc-bin grub-efi-amd64-bin gcc libc6-dev

echo "=== [2/6] Создание пустого образа диска (${IMG_SIZE_MB} МБ, MBR + EFI + Root) ==="
rm -f "${IMG_NAME}"
truncate -s "${IMG_SIZE_MB}M" "${IMG_NAME}"
parted -s "${IMG_NAME}" mklabel msdos
parted -s "${IMG_NAME}" mkpart primary fat32 2MiB 100MiB
parted -s "${IMG_NAME}" set 1 boot on
parted -s "${IMG_NAME}" mkpart primary ext4 100MiB 100%

LOOP=$(losetup -fP --show "${IMG_NAME}")
cleanup() {
    set +e
    umount -lf "${MNT}/dev/pts" "${MNT}/dev" "${MNT}/proc" "${MNT}/sys" "${MNT}/boot/efi" "${MNT}" 2>/dev/null || true
    losetup -d "${LOOP}" 2>/dev/null || true
}
trap cleanup EXIT

mkfs.vfat -F 32 -n "KOS27_EFI" "${LOOP}p1"
mkfs.ext4 -q -F -L "KOS27_ROOT" "${LOOP}p2"

mkdir -p "${MNT}"
mount "${LOOP}p2" "${MNT}"
mkdir -p "${MNT}/boot/efi"
mount "${LOOP}p1" "${MNT}/boot/efi"

echo "=== [3/6] Установка минимальной базовой системы + драйверы HP ProBook 420 G2 ==="
debootstrap --arch=amd64 --variant=minbase \
    --components=main,contrib,non-free,non-free-firmware \
    bookworm "${MNT}" http://deb.debian.org/debian

cat > "${MNT}/etc/apt/sources.list" << 'EOF'
deb http://deb.debian.org/debian bookworm main contrib non-free non-free-firmware
deb http://deb.debian.org/debian bookworm-updates main contrib non-free non-free-firmware
EOF

mount --bind /dev     "${MNT}/dev"
mount --bind /dev/pts "${MNT}/dev/pts"
mount --bind /proc    "${MNT}/proc"
mount --bind /sys     "${MNT}/sys"

chroot "${MNT}" /bin/bash -e << 'CHROOT_EOF'
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
    linux-image-amd64 systemd-sysv dbus udev \
    grub-pc grub-efi-amd64-bin \
    network-manager wpasupplicant wireless-tools rfkill pciutils \
    firmware-iwlwifi firmware-realtek firmware-brcm80211 firmware-atheros firmware-misc-nonfree \
    alsa-utils curl ca-certificates gcc libc6-dev kbd
apt-get clean
rm -rf /var/lib/apt/lists/*
CHROOT_EOF

echo "=== [4/6] Компиляция оболочки KOS27 и копирование студийных звуков ==="
mkdir -p "${MNT}/usr/share/kos27/sounds" "${MNT}/var/lib/kos27/drive_c" "${MNT}/tmp/kos_src"
cp src/kos27_shell.c src/kos27_assets.h "${MNT}/tmp/kos_src/"
cp assets/sounds/*.wav "${MNT}/usr/share/kos27/sounds/"
cp scripts/kos27-init.sh "${MNT}/usr/local/bin/kos27-init.sh"
chmod +x "${MNT}/usr/local/bin/kos27-init.sh"

chroot "${MNT}" /bin/bash -e << 'CHROOT_EOF'
gcc -O2 -Wall -Wextra -Werror -pthread -I/tmp/kos_src /tmp/kos_src/kos27_shell.c -o /usr/local/bin/kos27-shell
chmod +x /usr/local/bin/kos27-shell
rm -rf /tmp/kos_src
apt-get purge -y -qq gcc libc6-dev && apt-get autoremove -y -qq && apt-get clean
CHROOT_EOF

echo "=== [5/6] Полное скрытие следов Linux (тихий GRUB + автозапуск KOS27) ==="
ROOT_UUID=$(blkid -s UUID -o value "${LOOP}p2")
EFI_UUID=$(blkid -s UUID -o value "${LOOP}p1")
cat > "${MNT}/etc/fstab" << EOF
UUID=${ROOT_UUID} / ext4 errors=remount-ro 0 1
UUID=${EFI_UUID} /boot/efi vfat umask=0077 0 2
EOF

echo "kos27" > "${MNT}/etc/hostname"

# Disable login tty1 and replace with our full-screen KOS27 Shell service!
rm -f "${MNT}/etc/systemd/system/getty.target.wants/getty@tty1.service"
cat > "${MNT}/etc/systemd/system/kos27.service" << 'EOF'
[Unit]
Description=KOS27 Home Desktop
After=systemd-udev-settle.service NetworkManager.service sound.target
Wants=NetworkManager.service

[Service]
Type=simple
ExecStart=/usr/local/bin/kos27-init.sh
StandardInput=tty
StandardOutput=null
StandardError=null
TTYPath=/dev/tty1
TTYReset=yes
TTYVHangup=yes
Restart=always

[Install]
WantedBy=multi-user.target
EOF

ln -sf /etc/systemd/system/kos27.service "${MNT}/etc/systemd/system/multi-user.target.wants/kos27.service"

# 100% Silent GRUB (No menu, no penguins, no kernel logs, no blinking cursor!)
cat > "${MNT}/etc/default/grub" << 'EOF'
GRUB_DEFAULT=0
GRUB_TIMEOUT=0
GRUB_TIMEOUT_STYLE=hidden
GRUB_RECORDFAIL_TIMEOUT=0
GRUB_DISTRIBUTOR="KOS27"
GRUB_CMDLINE_LINUX_DEFAULT="quiet loglevel=0 rd.udev.log_level=0 udev.log_priority=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false fbcon=nodefer"
GRUB_CMDLINE_LINUX=""
GRUB_GFXMODE=auto
GRUB_GFXPAYLOAD_LINUX=keep
EOF

echo "=== [6/6] Установка загрузчика (Legacy MBR + UEFI) для Rufus ==="
chroot "${MNT}" /bin/bash -e << CHROOT_EOF
update-grub
grub-install --target=i386-pc --recheck --force "${LOOP}"
grub-install --target=x86_64-efi --efi-directory=/boot/efi --bootloader-id=KOS27 --removable --no-nvram
CHROOT_EOF

sync
echo "=================================================================="
echo "ГОТОВО! Образ ${IMG_NAME} успешно собран — записывай в Rufus!"
echo "=================================================================="
