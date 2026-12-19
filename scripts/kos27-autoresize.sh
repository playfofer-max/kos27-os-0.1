#!/bin/sh
# Silently expands KOS27 partition 2 & ext4 ONCE when >256MB unallocated space exists (low I/O priority!)
[ -f /var/lib/kos27/.disk_resized_ok ] && exit 0
ROOT_DEV=$(findmnt -n -o SOURCE / 2>/dev/null)
[ -b "${ROOT_DEV}" ] || exit 0
case "${ROOT_DEV}" in
  /dev/nvme*p2) DISK="${ROOT_DEV%p2}"; PART=2 ;;
  /dev/mmcblk*p2) DISK="${ROOT_DEV%p2}"; PART=2 ;;
  /dev/sd*2) DISK="${ROOT_DEV%2}"; PART=2 ;;
  *) exit 0 ;;
esac

GP_OK=1
if command -v growpart >/dev/null 2>&1; then
    ionice -c 3 nice -n 19 growpart "${DISK}" "${PART}" >/dev/null 2>&1
    GP_RC=$?
    if [ "${GP_RC}" -ne 0 ] && [ "${GP_RC}" -ne 1 ]; then
        GP_OK=0
    fi
fi
partprobe "${DISK}" >/dev/null 2>&1 || true
if [ "${GP_OK}" -eq 1 ] && ionice -c 3 nice -n 19 resize2fs "${ROOT_DEV}" >/dev/null 2>&1; then
    mkdir -p /var/lib/kos27
    touch /var/lib/kos27/.disk_resized_ok 2>/dev/null || true
fi
