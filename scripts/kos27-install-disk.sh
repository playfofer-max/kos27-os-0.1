#!/usr/bin/env bash
# Installs KOS27 from USB directly onto an internal HDD/SSD (up to 500 GB / 2 TB!) using ALL disk space!
set -euo pipefail
CMD="${1:-list}"
ROOT_DEV=$(findmnt -n -o SOURCE / 2>/dev/null || true)
ROOT_PK=$(lsblk -no PKNAME "${ROOT_DEV}" 2>/dev/null | head -n 1 || true)

if [ "${CMD}" = "list" ]; then
    lsblk -d -b -n -o NAME,TYPE,SIZE,MODEL 2>/dev/null | while read -r name type size model; do
        [ "${type}" = "disk" ] || continue
        [ "${name}" = "${ROOT_PK}" ] && continue
        case "${name}" in loop*|sr*|zram*|ram*) continue ;; esac
        size_mb=$((size / 1048576))
        [ "${size_mb}" -lt 4000 ] && continue
        echo "/dev/${name}|${size_mb}|${model:-SATA/NVMe Disk}"
    done
    exit 0
fi

if [ "${CMD}" = "install" ] && [ -n "${2:-}" ]; then
    TARGET="$2"
    [ -b "${TARGET}" ] || { echo "Диск не найден"; exit 1; }
    [ "${TARGET}" = "/dev/${ROOT_PK}" ] && { echo "Нельзя ставить поверх текущей флешки"; exit 1; }

    # Unmount any mounted partitions on target disk
    for p in $(lsblk -ln -o NAME "${TARGET}" | tail -n +2); do
        umount -lf "/dev/${p}" 2>/dev/null || true
    done

    # Create clean MBR (supports up to 2 TB, ideal for 500 GB HDD/SSD + Legacy/UEFI on HP ProBook 420 G2!)
    parted -s "${TARGET}" mklabel msdos
    parted -s "${TARGET}" mkpart primary fat32 2MiB 128MiB
    parted -s "${TARGET}" set 1 boot on
    parted -s "${TARGET}" mkpart primary ext4 128MiB 100%
    partprobe "${TARGET}" || true
    sleep 1

    case "${TARGET}" in
      /dev/nvme*|/dev/mmcblk*) P1="${TARGET}p1"; P2="${TARGET}p2" ;;
      *) P1="${TARGET}1"; P2="${TARGET}2" ;;
    esac

    mkfs.vfat -F 32 -n "KOS27_EFI" "${P1}" >/dev/null
    mkfs.ext4 -q -F -m 1 -L "KOS27_ROOT" "${P2}"

    IMNT="/mnt/kos27_install_target"
    mkdir -p "${IMNT}"
    mount "${P2}" "${IMNT}"
    mkdir -p "${IMNT}/boot/efi"
    mount "${P1}" "${IMNT}/boot/efi"

    # Copy entire running KOS27 root cleanly onto the 500 GB HDD/SSD
    rsync -aAX --exclude='/dev/*' --exclude='/proc/*' --exclude='/sys/*' --exclude='/tmp/*' \
          --exclude='/run/*' --exclude='/mnt/*' --exclude='/media/*' --exclude='/var/log/*' --exclude='/lost+found' \
          / "${IMNT}/"

    mkdir -p "${IMNT}/dev" "${IMNT}/proc" "${IMNT}/sys" "${IMNT}/tmp" "${IMNT}/run" "${IMNT}/mnt" "${IMNT}/media"
    chmod 1777 "${IMNT}/tmp"
    rm -f "${IMNT}/var/lib/kos27/.disk_resized_ok"

    ROOT_UUID=$(blkid -s UUID -o value "${P2}")
    EFI_UUID=$(blkid -s UUID -o value "${P1}")
    cat > "${IMNT}/etc/fstab" << EOF
UUID=${ROOT_UUID} / ext4 noatime,nodiratime,commit=60,errors=remount-ro 0 1
UUID=${EFI_UUID} /boot/efi vfat noatime,umask=0077 0 2
tmpfs /tmp tmpfs defaults,nosuid,nodev,size=512M 0 0
tmpfs /var/log tmpfs defaults,nosuid,nodev,noexec,size=64M 0 0
EOF

    VMLINUZ=$(basename "$(ls "${IMNT}"/boot/vmlinuz-* | head -n 1)")
    INITRD=$(basename "$(ls "${IMNT}"/boot/initrd.img-* | head -n 1)")
    mkdir -p "${IMNT}/boot/grub"
    cat > "${IMNT}/boot/grub/grub.cfg" << EOF
set timeout=2
set default=0
insmod part_msdos
insmod ext2
insmod fat
insmod search_fs_uuid

menuentry "KOS27 v18.3 (HP ProBook - Intel HD 5500 3D Graphics)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    if [ "\$grub_platform" = "efi" ]; then
        insmod efi_gop
        insmod efi_uga
        set gfxpayload=keep
    else
        set gfxpayload=text
    fi
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait quiet loglevel=0 rd.udev.log_level=0 udev.log_priority=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false i915.modeset=1 i915.enable_rc6=1 i915.enable_psr=0 i915.enable_fbc=0 i915.enable_dc=0
    initrd /boot/${INITRD}
}

menuentry "KOS27 v18.3 (External HDMI / VGA High-Res - Full HD / 2K / 4K)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    if [ "\$grub_platform" = "efi" ]; then
        insmod efi_gop
        insmod efi_uga
        set gfxpayload=keep
    else
        set gfxpayload=text
    fi
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait quiet loglevel=0 rd.udev.log_level=0 udev.log_priority=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false video=eDP-1:d i915.modeset=1 i915.enable_rc6=1 i915.enable_psr=0 i915.enable_fbc=0 i915.enable_dc=0
    initrd /boot/${INITRD}
}

menuentry "KOS27 v18.3 (Safe Graphics / VESA-UEFI 2D)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    insmod all_video
    set gfxpayload=1024x768x32,1024x768,auto
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait nomodeset quiet loglevel=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false
    initrd /boot/${INITRD}
}
EOF

    grub-install --target=i386-pc --boot-directory="${IMNT}/boot" --recheck --force "${TARGET}" >/dev/null 2>&1
    grub-install --target=x86_64-efi --boot-directory="${IMNT}/boot" --efi-directory="${IMNT}/boot/efi" --bootloader-id=KOS27 --removable --no-nvram >/dev/null 2>&1
    mkdir -p "${IMNT}/boot/efi/EFI/BOOT" "${IMNT}/boot/efi/EFI/KOS27"
    for efi_cfg in "${IMNT}/boot/efi/EFI/BOOT/grub.cfg" "${IMNT}/boot/efi/EFI/KOS27/grub.cfg"; do
        cat > "${efi_cfg}" << EOF
search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
set prefix=(\$root)/boot/grub
configfile (\$root)/boot/grub/grub.cfg
EOF
    done

    sync
    umount -lf "${IMNT}/boot/efi" "${IMNT}" 2>/dev/null || true
    echo "OK"
    exit 0
fi
