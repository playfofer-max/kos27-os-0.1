#!/usr/bin/env bash
set -euo pipefail

IMG_NAME="kos27-v16-probook-ru.img"
IMG_SIZE_MB=3900
MNT="/mnt/kos27_build"
APT_CACHE="/tmp/kos27_apt_cache"
SING_VER="1.10.7"

if [ "$(id -u)" -ne 0 ]; then
    echo "Запустите через sudo: sudo bash build_kos27_img.sh"
    exit 1
fi

echo "=== [1/7] Инструменты сборки ==="
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq debootstrap parted dosfstools e2fsprogs grub2-common grub-pc-bin grub-efi-amd64-bin curl tar

echo "=== [2/7] Создание базового образа (${IMG_SIZE_MB} МБ, авто-расширение до 500 ГБ / 2 ТБ!) ==="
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
}
trap cleanup EXIT

mkfs.vfat -F 32 -n "KOS27_EFI" "${LOOP}p1"
mkfs.ext4 -q -F -m 1 -L "KOS27_ROOT" "${LOOP}p2"

mkdir -p "${MNT}" "${APT_CACHE}/partial"
mount "${LOOP}p2" "${MNT}"
mkdir -p "${MNT}/boot/efi"
mount "${LOOP}p1" "${MNT}/boot/efi"

echo "=== [3/7] Базовая система + Intel i915/ProBook прошивки + 500 ГБ HDD/SSD + Chromium + Bluetooth + mpv ==="
debootstrap --arch=amd64 --variant=minbase \
    --components=main,contrib,non-free,non-free-firmware \
    bookworm "${MNT}" http://deb.debian.org/debian

cat > "${MNT}/etc/apt/sources.list" << 'EOF'
deb http://deb.debian.org/debian bookworm main contrib non-free non-free-firmware
deb http://deb.debian.org/debian bookworm-updates main contrib non-free non-free-firmware
EOF

mkdir -p "${MNT}/var/cache/apt/archives"
mount --bind "${APT_CACHE}" "${MNT}/var/cache/apt/archives"
mount --bind /dev           "${MNT}/dev"
mount --bind /dev/pts       "${MNT}/dev/pts"
mount --bind /proc          "${MNT}/proc"
mount --bind /sys           "${MNT}/sys"

chroot "${MNT}" /bin/bash -e << 'CHROOT_EOF'
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
    linux-image-amd64 systemd-sysv dbus udev \
    cloud-guest-utils parted dosfstools e2fsprogs ntfs-3g exfatprogs rsync \
    grub2-common grub-pc-bin grub-efi-amd64-bin \
    network-manager wpasupplicant wireless-tools rfkill pciutils iproute2 \
    bluez pulseaudio pulseaudio-module-bluetooth pulseaudio-utils alsa-utils \
    firmware-misc-nonfree firmware-iwlwifi firmware-realtek firmware-brcm80211 firmware-atheros \
    xserver-xorg-core xserver-xorg-input-libinput xserver-xorg-video-fbdev \
    xinit openbox x11-xkb-utils x11-xserver-utils fonts-dejavu-core \
    chromium chromium-l10n mpv \
    v4l-utils python3-minimal curl ca-certificates gcc libc6-dev kbd

# Preload Intel i915 GPU and USB storage drivers right inside initramfs!
cat >> /etc/initramfs-tools/modules << 'MODS_EOF'
i915
drm_kms_helper
usbhid
hid_generic
ehci_pci
xhci_pci
usb_storage
uas
MODS_EOF
update-initramfs -u -k all
rm -rf /var/lib/apt/lists/*
CHROOT_EOF

echo "=== [4/7] Установка VPN-ядра sing-box v${SING_VER} ==="
curl -fsSL "https://github.com/SagerNet/sing-box/releases/download/v${SING_VER}/sing-box-${SING_VER}-linux-amd64.tar.gz" -o /tmp/sing-box.tar.gz
tar -xzf /tmp/sing-box.tar.gz -C /tmp
cp "/tmp/sing-box-${SING_VER}-linux-amd64/sing-box" "${MNT}/usr/local/bin/sing-box"
chmod +x "${MNT}/usr/local/bin/sing-box"
rm -rf /tmp/sing-box.tar.gz "/tmp/sing-box-${SING_VER}-linux-amd64"

echo "=== [5/7] Сборка оболочки KOS27 v16.1 (HP ProBook Fixed Graphics + Daily Driver) ==="
mkdir -p "${MNT}/usr/share/kos27/sounds" "${MNT}/var/lib/kos27/drive_c/Zagruzki" "${MNT}/tmp/kos_src"
cp src/*.c src/*.h "${MNT}/tmp/kos_src/"
cp assets/sounds/*.wav "${MNT}/usr/share/kos27/sounds/"
cp scripts/kos27-init.sh         "${MNT}/usr/local/bin/kos27-init.sh"
cp scripts/kos27-vpn.py          "${MNT}/usr/local/bin/kos27-vpn.py"
cp scripts/kos27-browser.sh      "${MNT}/usr/local/bin/kos27-browser.sh"
cp scripts/kos27-xsession.sh     "${MNT}/usr/local/bin/kos27-xsession.sh"
cp scripts/kos27-autoresize.sh   "${MNT}/usr/local/bin/kos27-autoresize.sh"
cp scripts/kos27-disks.sh        "${MNT}/usr/local/bin/kos27-disks.sh"
cp scripts/kos27-install-disk.sh "${MNT}/usr/local/bin/kos27-install-disk.sh"
cp scripts/kos27-video.sh        "${MNT}/usr/local/bin/kos27-video.sh"
chmod +x "${MNT}/usr/local/bin/"kos27-*

chroot "${MNT}" /bin/bash -e << 'CHROOT_EOF'
gcc -O2 -Wall -Wextra -Werror -pthread -I/tmp/kos_src /tmp/kos_src/kos27_shell.c -o /usr/local/bin/kos27-shell
chmod +x /usr/local/bin/kos27-shell
rm -rf /tmp/kos_src
apt-get purge -y -qq gcc libc6-dev && apt-get autoremove -y -qq
CHROOT_EOF

echo "=== [6/7] Тихий автозапуск KOS27 (0 следов Linux + надёжный tty1) ==="
ROOT_UUID=$(blkid -s UUID -o value "${LOOP}p2")
EFI_UUID=$(blkid -s UUID -o value "${LOOP}p1")
cat > "${MNT}/etc/fstab" << EOF
UUID=${ROOT_UUID} / ext4 errors=remount-ro 0 1
UUID=${EFI_UUID} /boot/efi vfat umask=0077 0 2
EOF
echo "kos27" > "${MNT}/etc/hostname"

rm -f "${MNT}/etc/systemd/system/getty.target.wants/getty@tty1.service"
ln -sf /dev/null "${MNT}/etc/systemd/system/getty@tty1.service"
cat > "${MNT}/etc/systemd/system/kos27.service" << 'EOF'
[Unit]
Description=KOS27 Home Desktop
After=local-fs.target systemd-user-sessions.service
Wants=NetworkManager.service bluetooth.service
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
Restart=always
RestartSec=1

[Install]
WantedBy=multi-user.target
EOF
ln -sf /etc/systemd/system/kos27.service "${MNT}/etc/systemd/system/multi-user.target.wants/kos27.service"

echo "=== [7/7] Установка загрузчика GRUB (Legacy BIOS + UEFI + Safe Graphics) ==="
VMLINUZ=$(basename "$(ls "${MNT}"/boot/vmlinuz-* | head -n 1)")
INITRD=$(basename "$(ls "${MNT}"/boot/initrd.img-* | head -n 1)")

mkdir -p "${MNT}/boot/grub"
cat > "${MNT}/boot/grub/grub.cfg" << EOF
set timeout=2
set default=0
insmod part_msdos
insmod ext2
insmod fat
insmod search_fs_uuid

menuentry "KOS27 v16.1 (HP ProBook - Intel HD Graphics)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    if [ "\$grub_platform" = "efi" ]; then
        insmod efi_gop
        insmod efi_uga
        set gfxpayload=keep
    else
        set gfxpayload=text
    fi
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait quiet loglevel=0 rd.udev.log_level=0 udev.log_priority=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false i915.modeset=1 i915.enable_psr=0 i915.enable_fbc=0 i915.enable_dc=0
    initrd /boot/${INITRD}
}

menuentry "KOS27 v16.1 (Safe Graphics / VESA-UEFI)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    insmod all_video
    set gfxpayload=1024x768x32,1024x768,auto
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait nomodeset quiet loglevel=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false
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

sync
ls -lh "${IMG_NAME}"
echo "ГОТОВО! Образ ${IMG_NAME} (v16.1) успешно собран!"
