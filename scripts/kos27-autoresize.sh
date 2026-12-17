#!/bin/sh
# Silently expands KOS27 partition 2 & ext4 filesystem to fill ANY disk (64GB USB, 500GB HDD, 1TB/2TB SSD)!
ROOT_DEV=$(findmnt -n -o SOURCE / 2>/dev/null)
[ -b "${ROOT_DEV}" ] || exit 0
case "${ROOT_DEV}" in
  /dev/nvme*p2) DISK="${ROOT_DEV%p2}"; PART=2 ;;
  /dev/mmcblk*p2) DISK="${ROOT_DEV%p2}"; PART=2 ;;
  /dev/sd*2) DISK="${ROOT_DEV%2}"; PART=2 ;;
  *) exit 0 ;;
esac

if command -v growpart >/dev/null 2>&1; then
    growpart "${DISK}" "${PART}" >/dev/null 2>&1 || true
fi
partprobe "${DISK}" >/dev/null 2>&1 || true
resize2fs "${ROOT_DEV}" >/dev/null 2>&1 || true
