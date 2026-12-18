#!/usr/bin/env bash
# KOS27 v18.6 Disk Manager & Installer (used directly inside Windows 98 Setup Wizard!)
# Usage:
#   kos27-install-disk.sh list
#   kos27-install-disk.sh format <target_disk>
#   kos27-install-disk.sh install <target_disk> [skip_format]
set -euo pipefail
CMD="${1:-list}"
ROOT_DEV=$(findmnt -n -o SOURCE / 2>/dev/null || true)
ROOT_PK=$(lsblk -no PKNAME "${ROOT_DEV}" 2>/dev/null | head -n 1 || true)

if [ "${CMD}" = "list" ]; then
    python3 - "${ROOT_PK}" << 'PYEOF'
import json, subprocess, sys
root_pk = sys.argv[1] if len(sys.argv) > 1 else ""
try:
    raw = subprocess.check_output(["lsblk", "-J", "-d", "-b", "-o", "NAME,TYPE,SIZE,MODEL,TRAN"], stderr=subprocess.DEVNULL, text=True)
    data = json.loads(raw)
except Exception:
    raise SystemExit(0)

for d in data.get("blockdevices", []):
    if d.get("type") != "disk":
        continue
    name = d.get("name") or ""
    if not name or name == root_pk:
        continue
    if name.startswith(("loop", "sr", "zram", "ram")):
        continue
    try:
        size_mb = int(d.get("size") or 0) // 1048576
    except Exception:
        size_mb = 0
    if size_mb < 4000:
        continue
    model = (d.get("model") or "").replace("|", " ").strip()
    tran  = (d.get("tran") or "").strip().upper()
    label = f"{model} ({tran})" if (model and tran) else (model or f"{tran or 'SATA/NVMe'} Disk")
    print(f"/dev/{name}|{size_mb}|{label}")
PYEOF
    exit 0
fi

format_target_disk() {
    local TARGET="$1"
    [ -b "${TARGET}" ] || { echo "ERR|Диск не найден: ${TARGET}"; exit 1; }
    [ "${TARGET}" = "/dev/${ROOT_PK}" ] && { echo "ERR|Нельзя форматировать загрузочную флешку"; exit 1; }

    echo "PROG|8|Размонтирование разделов на ${TARGET}..."
    for p in $(lsblk -ln -o NAME "${TARGET}" 2>/dev/null | tail -n +2); do
        swapoff "/dev/${p}" 2>/dev/null || true
        umount -lf "/dev/${p}" 2>/dev/null || true
    done

    echo "PROG|14|Создание таблицы разделов MBR (FAT32 EFI + EXT4 100%)..."
    parted -s "${TARGET}" mklabel msdos
    parted -s "${TARGET}" mkpart primary fat32 2MiB 128MiB
    parted -s "${TARGET}" set 1 boot on
    parted -s "${TARGET}" mkpart primary ext4 128MiB 100%
    partprobe "${TARGET}" 2>/dev/null || true
    command -v udevadm >/dev/null 2>&1 && udevadm settle --timeout=8 2>/dev/null || true
    sleep 1

    case "${TARGET}" in
      /dev/nvme*|/dev/mmcblk*) P1="${TARGET}p1"; P2="${TARGET}p2" ;;
      *) P1="${TARGET}1"; P2="${TARGET}2" ;;
    esac

    echo "PROG|20|Форматирование разделов FAT32 (EFI) и EXT4 (KOS27)..."
    [ -b "${P1}" ] && [ -b "${P2}" ] || { echo "ERR|Разделы ${P1}/${P2} не появились после разметки"; exit 1; }
    mkfs.vfat -F 32 -n "KOS27_EFI" "${P1}" >/dev/null
    mkfs.ext4 -q -F -m 1 -L "KOS27_ROOT" "${P2}"
    sync
}

if [ "${CMD}" = "format" ] && [ -n "${2:-}" ]; then
    format_target_disk "$2"
    echo "OK|Диск $2 отформатирован (FAT32 + EXT4)!"
    exit 0
fi

if [ "${CMD}" = "install" ] && [ -n "${2:-}" ]; then
    TARGET="$2"
    SKIP_FMT="${3:-0}"
    [ -b "${TARGET}" ] || { echo "ERR|Диск не найден: ${TARGET}"; exit 1; }
    [ "${TARGET}" = "/dev/${ROOT_PK}" ] && { echo "ERR|Нельзя ставить поверх текущей флешки"; exit 1; }

    case "${TARGET}" in
      /dev/nvme*|/dev/mmcblk*) P1="${TARGET}p1"; P2="${TARGET}p2" ;;
      *) P1="${TARGET}1"; P2="${TARGET}2" ;;
    esac

    if [ "${SKIP_FMT}" != "1" ] || [ ! -b "${P1}" ] || [ ! -b "${P2}" ]; then
        format_target_disk "${TARGET}"
    else
        echo "PROG|20|Использование отформатированных разделов ${P1}, ${P2}..."
        umount -lf "${P1}" "${P2}" 2>/dev/null || true
    fi

    IMNT="/mnt/kos27_install_target"
    mkdir -p "${IMNT}"
    mount "${P2}" "${IMNT}"
    mkdir -p "${IMNT}/boot/efi"
    mount "${P1}" "${IMNT}/boot/efi"

    cleanup_imnt() {
        set +e
        umount -lf "${IMNT}/boot/efi" "${IMNT}" 2>/dev/null || true
    }
    trap cleanup_imnt EXIT

    echo "PROG|30|Копирование файлов KOS27 v18.6 на жёсткий диск (это займёт ~2 мин.)..."
    rsync -aAX --exclude='/dev/*' --exclude='/proc/*' --exclude='/sys/*' --exclude='/tmp/*' \
          --exclude='/run/*' --exclude='/mnt/*' --exclude='/media/*' --exclude='/var/log/*' --exclude='/lost+found' \
          / "${IMNT}/"

    echo "PROG|82|Настройка fstab и сохранение профиля пользователя..."
    mkdir -p "${IMNT}/dev" "${IMNT}/proc" "${IMNT}/sys" "${IMNT}/tmp" "${IMNT}/run" "${IMNT}/mnt" "${IMNT}/media" "${IMNT}/var/log"
    chmod 1777 "${IMNT}/tmp"
    rm -f "${IMNT}/var/lib/kos27/.disk_resized_ok"

    # Copy freshly written config.ini & display.conf onto target HDD so HDD boots straight to desktop!
    mkdir -p "${IMNT}/var/lib/kos27"
    [ -f /var/lib/kos27/config.ini ]   && cp -f /var/lib/kos27/config.ini   "${IMNT}/var/lib/kos27/config.ini"
    [ -f /var/lib/kos27/display.conf ] && cp -f /var/lib/kos27/display.conf "${IMNT}/var/lib/kos27/display.conf"

    ROOT_UUID=$(blkid -s UUID -o value "${P2}")
    EFI_UUID=$(blkid -s UUID -o value "${P1}")
    cat > "${IMNT}/etc/fstab" << EOF
UUID=${ROOT_UUID} / ext4 noatime,nodiratime,commit=60,errors=remount-ro 0 1
UUID=${EFI_UUID} /boot/efi vfat noatime,umask=0077 0 2
tmpfs /tmp tmpfs defaults,nosuid,nodev,size=512M 0 0
tmpfs /var/log tmpfs defaults,nosuid,nodev,noexec,size=64M 0 0
EOF

    echo "PROG|90|Установка загрузчика GRUB (Legacy BIOS + UEFI) на ${TARGET}..."
    VMLINUZ=$(basename "$(ls "${IMNT}"/boot/vmlinuz-* | sort -V | tail -n 1)")
    INITRD=$(basename "$(ls "${IMNT}"/boot/initrd.img-* | sort -V | tail -n 1)")
    mkdir -p "${IMNT}/boot/grub"
    cat > "${IMNT}/boot/grub/grub.cfg" << EOF
set timeout=2
set default=0
insmod part_msdos
insmod ext2
insmod fat
insmod search_fs_uuid

menuentry "KOS27 v18.6 (HP ProBook - Intel HD 5500 3D Graphics)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    if [ "\$grub_platform" = "efi" ]; then
        insmod efi_gop
        insmod efi_uga
        set gfxpayload=keep
    else
        set gfxpayload=text
    fi
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait quiet loglevel=0 rd.udev.log_level=0 udev.log_priority=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false i915.modeset=1 i915.fastboot=1 i915.enable_psr=0 i915.enable_fbc=0 intel_pstate=active
    initrd /boot/${INITRD}
}

menuentry "KOS27 v18.6 (External HDMI / VGA High-Res - Full HD / 2K / 4K)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    if [ "\$grub_platform" = "efi" ]; then
        insmod efi_gop
        insmod efi_uga
        set gfxpayload=keep
    else
        set gfxpayload=text
    fi
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait quiet loglevel=0 rd.udev.log_level=0 udev.log_priority=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false video=eDP-1:d i915.modeset=1 i915.fastboot=1 i915.enable_psr=0 i915.enable_fbc=0 intel_pstate=active
    initrd /boot/${INITRD}
}

menuentry "KOS27 v18.6 (Safe Graphics / VESA-UEFI 2D)" {
    search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
    insmod all_video
    set gfxpayload=1024x768x32,1024x768,auto
    linux /boot/${VMLINUZ} root=UUID=${ROOT_UUID} ro rootwait nomodeset quiet loglevel=0 logo.nologo vt.global_cursor_default=0 consoleblank=0 systemd.show_status=false
    initrd /boot/${INITRD}
}
EOF

    GRUB_OK=0
    : > /var/log/kos27-grub.log 2>/dev/null || true
    if grub-install --target=i386-pc --boot-directory="${IMNT}/boot" --recheck --force "${TARGET}" >>/var/log/kos27-grub.log 2>&1; then
        GRUB_OK=1
    fi
    if grub-install --target=x86_64-efi --boot-directory="${IMNT}/boot" --efi-directory="${IMNT}/boot/efi" --bootloader-id=KOS27 --removable --no-nvram >>/var/log/kos27-grub.log 2>&1; then
        GRUB_OK=1
    fi
    if [ "${GRUB_OK}" -eq 0 ]; then
        echo "ERR|Не удалось установить загрузчик GRUB (см. /var/log/kos27-grub.log)"
        exit 1
    fi
    mkdir -p "${IMNT}/boot/efi/EFI/BOOT" "${IMNT}/boot/efi/EFI/KOS27"
    for efi_cfg in "${IMNT}/boot/efi/EFI/BOOT/grub.cfg" "${IMNT}/boot/efi/EFI/KOS27/grub.cfg"; do
        cat > "${efi_cfg}" << EOF
search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
set prefix=(\$root)/boot/grub
configfile (\$root)/boot/grub/grub.cfg
EOF
    done

    echo "PROG|97|Синхронизация данных с жёстким диском..."
    sync
    umount -lf "${IMNT}/boot/efi" "${IMNT}" 2>/dev/null || true
    trap - EXIT
    echo "OK|KOS27 установлена на ${TARGET}!"
    exit 0
fi
