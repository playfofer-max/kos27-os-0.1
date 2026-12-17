#!/bin/sh
# Auto-mounts external USB flash drives & secondary HDD/SSD partitions (NTFS/exFAT/FAT32/ext4) as D:, E:, F:, G:
CMD="${1:-scan}"
ROOT_DEV=$(findmnt -n -o SOURCE / 2>/dev/null)
ROOT_BASE=$(lsblk -no PKNAME "${ROOT_DEV}" 2>/dev/null | head -n 1)

if [ "${CMD}" = "eject" ] && [ -n "${2:-}" ]; then
    sync
    umount -l "$2" >/dev/null 2>&1 || true
    rmdir "$2" >/dev/null 2>&1 || true
    exit 0
fi

mkdir -p /media/kos27
LETTERS="D E F G"
idx=0

lsblk -rnb -o NAME,TYPE,SIZE,FSTYPE,LABEL,MOUNTPOINT 2>/dev/null | while read -r name type size fstype label mnt; do
    [ "${type}" = "part" ] || continue
    [ -n "${fstype}" ] || continue
    [ "${fstype}" = "swap" ] && continue
    dev="/dev/${name}"
    [ "${dev}" = "${ROOT_DEV}" ] && continue
    pk=$(lsblk -no PKNAME "${dev}" 2>/dev/null | head -n 1)
    # Skip EFI partition on the boot disk
    [ "${pk}" = "${ROOT_BASE}" ] && [ "${fstype}" = "vfat" ] && [ "${size}" -lt 200000000 ] && continue

    idx=$((idx + 1))
    [ "${idx}" -gt 4 ] && break
    letter=$(echo "${LETTERS}" | awk -v i="${idx}" '{print $i}')
    target="/media/kos27/${letter}"
    if [ -z "${mnt}" ]; then
        mkdir -p "${target}"
        if [ "${fstype}" = "ntfs" ]; then
            ntfs-3g -o rw,utf8 "${dev}" "${target}" >/dev/null 2>&1 || mount -o ro "${dev}" "${target}" >/dev/null 2>&1 || continue
        elif [ "${fstype}" = "vfat" ] || [ "${fstype}" = "exfat" ]; then
            mount -o rw,iocharset=utf8 "${dev}" "${target}" >/dev/null 2>&1 || mount "${dev}" "${target}" >/dev/null 2>&1 || continue
        else
            mount "${dev}" "${target}" >/dev/null 2>&1 || continue
        fi
        mnt="${target}"
    fi
    size_mb=$((size / 1048576))
    clean_lbl=$(printf '%s' "${label}" | sed 's/\\x20/ /g')
    [ -z "${clean_lbl}" ] && clean_lbl="Диск_${letter}"
    echo "${letter}|${dev}|${mnt}|${size_mb}|${clean_lbl}"
done
