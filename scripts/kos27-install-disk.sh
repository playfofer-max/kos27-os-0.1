#!/usr/bin/env bash
# KOS27 v20.5 Disk Manager & Installer (used directly inside Windows 98 Setup Wizard!)
# Usage:
#   kos27-install-disk.sh list
#   kos27-install-disk.sh format <target_disk>
#   kos27-install-disk.sh install <target_disk> [skip_format]
set -euo pipefail
CMD="${1:-list}"

resolve_root_disk() {
    local rdev rpk rtype
    rdev=$(findmnt -n -o SOURCE / 2>/dev/null || true)
    [ -n "${rdev}" ] || { echo ""; return 1; }
    rpk=$(lsblk -no PKNAME "${rdev}" 2>/dev/null | head -n 1 || true)
    if [ -z "${rpk}" ]; then
        # Fallback if root is directly on a whole-disk device
        rtype=$(lsblk -dno TYPE "${rdev}" 2>/dev/null | head -n 1 || true)
        if [ "${rtype}" = "disk" ]; then
            rpk=$(basename "${rdev}")
        fi
    fi
    [ -n "${rpk}" ] || { echo ""; return 1; }
    rtype=$(lsblk -dno TYPE "/dev/${rpk}" 2>/dev/null | head -n 1 || true)
    [ "${rtype}" = "disk" ] || { echo ""; return 1; }
    echo "${rpk}"
    return 0
}

validate_target_disk() {
    local target="$1"
    local root_pk="$2"
    if [ -z "${root_pk}" ]; then
        echo "ERR|Не удалось определить системный загрузочный диск — операция отменена ради безопасности"
        return 1
    fi
    case "${target}" in
        /dev/*) ;;
        *) echo "ERR|Некорректный путь устройства: ${target}"; return 1 ;;
    esac
    local bname
    bname=$(basename "${target}")
    if [ "/dev/${bname}" != "${target}" ]; then
        echo "ERR|Укажите целый физический диск (например /dev/sda): ${target}"
        return 1
    fi
    case "${bname}" in
        loop*|sr*|zram*|ram*|dm-*|md*)
            echo "ERR|Недопустимый тип устройства: ${target}"
            return 1
            ;;
    esac
    [ -b "${target}" ] || { echo "ERR|Диск не найден: ${target}"; return 1; }
    if [ "${bname}" = "${root_pk}" ] || [ "${target}" = "/dev/${root_pk}" ]; then
        echo "ERR|Нельзя форматировать или перезаписывать загрузочный диск (${target})"
        return 1
    fi
    local dtype dro
    dtype=$(lsblk -dno TYPE "${target}" 2>/dev/null | head -n 1 || true)
    if [ "${dtype}" != "disk" ]; then
        echo "ERR|Цель ${target} не является целым физическим диском (TYPE=${dtype:-unknown})"
        return 1
    fi
    dro=$(lsblk -dno RO "${target}" 2>/dev/null | head -n 1 | tr -d '[:space:]' || echo "1")
    if [ "${dro}" != "0" ] || [ ! -w "${target}" ]; then
        echo "ERR|Диск ${target} недоступен для записи (только чтение)"
        return 1
    fi
    return 0
}

# Safely unmounts ONLY KOS27 automounts (/media/kos27/*) and verifies ZERO busy mounts/swap remain!
ensure_target_unmounted() {
    local target="$1"
    local p dev mp sw_hit

    # Step 1: Gracefully unmount only partitions auto-mounted under /media/kos27/*
    while IFS= read -r p; do
        [ -n "${p}" ] || continue
        dev="/dev/${p}"
        while IFS= read -r mp; do
            [ -n "${mp}" ] || continue
            case "${mp}" in
                /media/kos27/*)
                    if ! umount "${mp}" 2>/dev/null; then
                        echo "ERR|Не удалось штатно отключить раздел ${dev} (${mp})"
                        return 1
                    fi
                    ;;
            esac
        done < <(findmnt -rn -S "${dev}" -o TARGET 2>/dev/null || true)
    done < <(lsblk -ln -o NAME "${target}" 2>/dev/null || true)

    # Step 2: Re-check ALL mounts and active swap on target disk (refuse if ANYTHING is still busy!)
    while IFS= read -r p; do
        [ -n "${p}" ] || continue
        dev="/dev/${p}"
        mp=$(findmnt -rn -S "${dev}" -o TARGET 2>/dev/null | head -n 1 || true)
        if [ -n "${mp}" ]; then
            echo "ERR|Диск занят: раздел ${dev} смонтирован в ${mp}"
            return 1
        fi
        sw_hit=$(awk -v d="${dev}" 'NR>1 && $1==d {print $1; exit}' /proc/swaps 2>/dev/null || true)
        if [ -n "${sw_hit}" ]; then
            echo "ERR|Диск занят: на разделе ${dev} активен файл/раздел подкачки (swap)"
            return 1
        fi
    done < <(lsblk -ln -o NAME "${target}" 2>/dev/null || true)
    return 0
}

partition_names() {
    local target="$1"
    case "${target}" in
        /dev/nvme*|/dev/mmcblk*) P1="${target}p1"; P2="${target}p2" ;;
        *)                       P1="${target}1";  P2="${target}2" ;;
    esac
}

verify_reusable_partitions() {
    local p1="$1"
    local p2="$2"
    [ -b "${p1}" ] && [ -b "${p2}" ] || {
        echo "ERR|Отсутствуют подготовленные разделы ${p1}/${p2} (режим skip_format отменил форматирование)"
        return 1
    }
    local fs1 fs2 lbl1 lbl2
    fs1=$(blkid -s TYPE -o value "${p1}" 2>/dev/null || true)
    fs2=$(blkid -s TYPE -o value "${p2}" 2>/dev/null || true)
    lbl1=$(blkid -s LABEL -o value "${p1}" 2>/dev/null || true)
    lbl2=$(blkid -s LABEL -o value "${p2}" 2>/dev/null || true)
    if [ "${fs1}" != "vfat" ] || [ "${lbl1}" != "KOS27_EFI" ]; then
        echo "ERR|Раздел ${p1} не соответствует KOS27_EFI (vfat): найдено ${fs1:-нет}/${lbl1:-нет}"
        return 1
    fi
    if [ "${fs2}" != "ext4" ] || [ "${lbl2}" != "KOS27_ROOT" ]; then
        echo "ERR|Раздел ${p2} не соответствует KOS27_ROOT (ext4): найдено ${fs2:-нет}/${lbl2:-нет}"
        return 1
    fi
    return 0
}

ROOT_PK=$(resolve_root_disk || true)

if [ "${CMD}" = "list" ]; then
    # Refuse to list disks if system root parent disk cannot be safely identified!
    [ -n "${ROOT_PK}" ] || exit 0
    for bd in /sys/block/*; do
        [ -d "${bd}" ] || continue
        name=$(basename "${bd}")
        case "${name}" in loop*|sr*|zram*|ram*|dm-*|md*) continue ;; esac
        [ "${name}" = "${ROOT_PK}" ] && continue
        [ -b "/dev/${name}" ] || continue
        ro=$(cat "${bd}/ro" 2>/dev/null || echo 1)
        [ "${ro}" = "0" ] || continue
        sectors=$(cat "${bd}/size" 2>/dev/null || echo 0)
        size_mb=$(( sectors / 2048 ))
        [ "${size_mb}" -lt 4000 ] && continue
        vendor=$(tr -d '\r\n|' < "${bd}/device/vendor" 2>/dev/null | sed 's/  */ /g; s/^ //; s/ $//' || true)
        model=$(tr -d '\r\n|' < "${bd}/device/model" 2>/dev/null | sed 's/  */ /g; s/^ //; s/ $//' || true)
        rem=$(cat "${bd}/removable" 2>/dev/null || echo 0)
        bus="SATA/NVMe"
        case "${name}" in nvme*) bus="NVMe" ;; mmcblk*) bus="MMC" ;; esac
        [ "${rem}" = "1" ] && bus="USB"
        label="${vendor:+${vendor} }${model}"
        label=$(printf '%s' "${label}" | sed 's/  */ /g; s/^ //; s/ $//')
        [ -n "${label}" ] || label="${bus} Disk"
        echo "/dev/${name}|${size_mb}|${label} (${bus})"
    done
    exit 0
fi

format_target_disk() {
    local TARGET="$1"
    validate_target_disk "${TARGET}" "${ROOT_PK}" || exit 1

    echo "PROG|8|Проверка и отключение разделов на ${TARGET}..."
    ensure_target_unmounted "${TARGET}" || exit 1

    echo "PROG|14|Разметка 4K Advanced Format (MBR: FAT32 EFI + EXT4 100%)..."
    parted -s -a optimal "${TARGET}" mklabel msdos
    parted -s -a optimal "${TARGET}" mkpart primary fat32 2MiB 130MiB
    parted -s "${TARGET}" set 1 boot on
    parted -s -a optimal "${TARGET}" mkpart primary ext4 130MiB 100%
    partprobe "${TARGET}" 2>/dev/null || true
    command -v udevadm >/dev/null 2>&1 && udevadm settle --timeout=8 2>/dev/null || true
    sleep 1

    partition_names "${TARGET}"

    echo "PROG|20|Форматирование разделов FAT32 (EFI) и EXT4 (KOS27)..."
    [ -b "${P1}" ] && [ -b "${P2}" ] || { echo "ERR|Разделы ${P1}/${P2} не появились после разметки"; exit 1; }
    mkfs.vfat -F 32 -n "KOS27_EFI" "${P1}" >/dev/null
    mkfs.ext4 -q -F -b 4096 -m 1 -O dir_index,extent,sparse_super,has_journal -L "KOS27_ROOT" "${P2}"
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
    validate_target_disk "${TARGET}" "${ROOT_PK}" || exit 1
    partition_names "${TARGET}"

    if [ "${SKIP_FMT}" = "1" ]; then
        echo "PROG|12|Проверка ранее отформатированных разделов ${P1}, ${P2}..."
        ensure_target_unmounted "${TARGET}" || exit 1
        verify_reusable_partitions "${P1}" "${P2}" || exit 1
        echo "PROG|20|Использование проверенных разделов ${P1}, ${P2}..."
    else
        format_target_disk "${TARGET}"
    fi

    # Register cleanup BEFORE the very first mount (isolated temp mountpoint!)
    IMNT=$(mktemp -d /mnt/kos27_install_XXXXXX)
    MNT_ROOT_OK=0
    MNT_EFI_OK=0
    cleanup_imnt() {
        set +e
        if [ "${MNT_EFI_OK}" -eq 1 ]; then
            umount "${IMNT}/boot/efi" 2>/dev/null || true
        fi
        if [ "${MNT_ROOT_OK}" -eq 1 ]; then
            umount "${IMNT}" 2>/dev/null || true
        fi
        rmdir "${IMNT}" 2>/dev/null || true
    }
    trap cleanup_imnt EXIT

    mount "${P2}" "${IMNT}"
    MNT_ROOT_OK=1
    mkdir -p "${IMNT}/boot/efi"
    mount "${P1}" "${IMNT}/boot/efi"
    MNT_EFI_OK=1

    /usr/local/bin/kos27-hdd-tune.sh >/dev/null 2>&1 || true
    echo "PROG|30|Копирование файлов KOS27 v20.5 на жёсткий диск (AF 4K, ~2 мин.)..."
    rsync -aAX --exclude='/dev/*' --exclude='/proc/*' --exclude='/sys/*' --exclude='/tmp/*' \
          --exclude='/run/*' --exclude='/mnt/*' --exclude='/media/*' --exclude='/var/log/*' \
          --exclude='/boot/efi' --exclude='/boot/efi/*' --exclude='/lost+found' \
          / "${IMNT}/"

    echo "PROG|82|Настройка fstab и сохранение профиля пользователя..."
    mkdir -p "${IMNT}/dev" "${IMNT}/proc" "${IMNT}/sys" "${IMNT}/tmp" "${IMNT}/run" "${IMNT}/mnt" "${IMNT}/media" "${IMNT}/var/log"
    chmod 1777 "${IMNT}/tmp"
    rm -f "${IMNT}/var/lib/kos27/.disk_resized_ok"

    mkdir -p "${IMNT}/var/lib/kos27"
    [ -f /var/lib/kos27/config.ini ]   && cp -f /var/lib/kos27/config.ini   "${IMNT}/var/lib/kos27/config.ini"
    [ -f /var/lib/kos27/display.conf ] && cp -f /var/lib/kos27/display.conf "${IMNT}/var/lib/kos27/display.conf"

    ROOT_UUID=$(blkid -s UUID -o value "${P2}")
    EFI_UUID=$(blkid -s UUID -o value "${P1}")
    cat > "${IMNT}/etc/fstab" << EOF
UUID=${ROOT_UUID} / ext4 noatime,nodiratime,commit=30,data=ordered,errors=remount-ro 0 1
UUID=${EFI_UUID} /boot/efi vfat noatime,umask=0077 0 2
tmpfs /tmp tmpfs defaults,nosuid,nodev,size=512M 0 0
tmpfs /var/log tmpfs defaults,nosuid,nodev,noexec,size=64M 0 0
EOF

    echo "PROG|90|Установка загрузчика GRUB (Legacy BIOS + UEFI) на ${TARGET}..."
    VMLINUZ=$(basename "$(ls "${IMNT}"/boot/vmlinuz-* | sort -V | tail -n 1)")
    INITRD=$(basename "$(ls "${IMNT}"/boot/initrd.img-* | sort -V | tail -n 1)")
    mkdir -p "${IMNT}/boot/grub"
    cat > "${IMNT}/boot/grub/grub.cfg" << EOF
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

    BIOS_OK=0
    EFI_OK=0
    : > /var/log/kos27-grub.log 2>/dev/null || true
    if grub-install --target=i386-pc --boot-directory="${IMNT}/boot" --recheck --force "${TARGET}" >>/var/log/kos27-grub.log 2>&1; then
        BIOS_OK=1
    fi
    if grub-install --target=x86_64-efi --boot-directory="${IMNT}/boot" --efi-directory="${IMNT}/boot/efi" --bootloader-id=KOS27 --removable --no-nvram >>/var/log/kos27-grub.log 2>&1; then
        EFI_OK=1
    fi
    if [ -d /sys/firmware/efi ]; then
        if [ "${EFI_OK}" -eq 0 ]; then
            echo "ERR|Не удалось установить UEFI-загрузчик GRUB (см. /var/log/kos27-grub.log)"
            exit 1
        fi
    else
        if [ "${BIOS_OK}" -eq 0 ]; then
            echo "ERR|Не удалось установить Legacy BIOS-загрузчик GRUB (см. /var/log/kos27-grub.log)"
            exit 1
        fi
    fi
    mkdir -p "${IMNT}/boot/efi/EFI/BOOT" "${IMNT}/boot/efi/EFI/KOS27"
    for efi_cfg in "${IMNT}/boot/efi/EFI/BOOT/grub.cfg" "${IMNT}/boot/efi/EFI/KOS27/grub.cfg"; do
        cat > "${efi_cfg}" << EOF
search --no-floppy --fs-uuid --set=root ${ROOT_UUID}
set prefix=(\$root)/boot/grub
configfile (\$root)/boot/grub/grub.cfg
EOF
    done

    echo "PROG|97|Синхронизация и безопасное отключение разделов..."
    sync
    if ! umount "${IMNT}/boot/efi"; then
        echo "ERR|Не удалось штатно отключить EFI-раздел (${P1})"
        exit 1
    fi
    MNT_EFI_OK=0
    if ! umount "${IMNT}"; then
        echo "ERR|Не удалось штатно отключить корневой раздел (${P2})"
        exit 1
    fi
    MNT_ROOT_OK=0
    rmdir "${IMNT}" 2>/dev/null || true
    trap - EXIT
    echo "OK|KOS27 установлена на ${TARGET}!"
    exit 0
fi
