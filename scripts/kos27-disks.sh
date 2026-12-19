#!/bin/sh
# Auto-mounts external USB flash drives & secondary HDD/SSD partitions (NTFS/exFAT/FAT32/ext4) as D:, E:, F:, G:
# Protects ALL EFI System Partitions (including Windows EFI on sda1!) from accidental write/delete.
CMD="${1:-scan}"

if [ "${CMD}" = "eject" ] && [ -n "${2:-}" ]; then
    sync
    umount -l "$2" >/dev/null 2>&1 || true
    rmdir "$2" >/dev/null 2>&1 || true
    exit 0
fi

python3 - << 'PYEOF'
import json, os, subprocess

def run(cmd):
    try:
        return subprocess.check_output(cmd, stderr=subprocess.DEVNULL, text=True).strip()
    except Exception:
        return ""

root_dev = run(["findmnt", "-n", "-o", "SOURCE", "/"])
root_base = run(["lsblk", "-no", "PKNAME", root_dev]) if root_dev else ""

raw = run(["lsblk", "-J", "-b", "-o", "NAME,TYPE,SIZE,FSTYPE,LABEL,MOUNTPOINT,PKNAME,PARTTYPE"])
if not raw:
    raise SystemExit(0)

try:
    data = json.loads(raw)
except Exception:
    raise SystemExit(0)

def iter_mountable(nodes, parent_name=""):
    for n in nodes or []:
        t = n.get("type")
        name = n.get("name") or ""
        pk = n.get("pkname") or parent_name
        children = n.get("children") or []
        if t == "part":
            yield n, pk
        elif t == "disk" and not children and (n.get("fstype") or "").strip():
            # Whole-disk superfloppy USB flash drive (formatted without MBR/GPT partition table)
            if not name.startswith(("loop", "sr", "zram", "ram")):
                yield n, name
        if children:
            yield from iter_mountable(children, name)

os.makedirs("/media/kos27", exist_ok=True)
letters = ["D", "E", "F", "G"]
idx = 0

EFI_PARTTYPES = {"c12a7328-f81f-11d2-ba4b-00a0c93ec93b", "0xef", "ef"}
EFI_LABELS = {"efi", "system", "esp", "kos27_efi"}

for node, pk in iter_mountable(data.get("blockdevices", [])):
    fstype = (node.get("fstype") or "").strip().lower()
    if not fstype or fstype in ("swap", "crypto_luks", "lvm2_member"):
        continue
    name = node.get("name") or ""
    if not name:
        continue
    dev = f"/dev/{name}"
    if dev == root_dev:
        continue
    try:
        size = int(node.get("size") or 0)
    except Exception:
        size = 0
    parttype = (node.get("parttype") or "").strip().lower()
    raw_lbl = (node.get("label") or "").replace("|", " ").strip()
    # Skip ANY EFI System Partition (boot USB OR internal Windows HDD!) so user never breaks BIOS/Windows boot!
    if parttype in EFI_PARTTYPES:
        continue
    if fstype == "vfat" and size < 314572800 and (pk == root_base or raw_lbl.lower() in EFI_LABELS):
        continue

    if idx >= len(letters):
        break
    letter = letters[idx]
    mnt = (node.get("mountpoint") or "").strip()
    if not mnt:
        target = f"/media/kos27/{letter}"
        os.makedirs(target, exist_ok=True)
        mounted = False
        if fstype == "ntfs":
            for cmd in (["ntfs-3g", "-o", "rw,utf8", dev, target], ["mount", "-t", "ntfs3", "-o", "ro,iocharset=utf8", dev, target], ["ntfs-3g", "-o", "ro,utf8", dev, target], ["mount", "-o", "ro", dev, target]):
                if subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0:
                    mounted = True
                    break
        elif fstype in ("vfat", "exfat"):
            for cmd in (["mount", "-o", "rw,iocharset=utf8", dev, target], ["mount", dev, target]):
                if subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0:
                    mounted = True
                    break
        else:
            if subprocess.run(["mount", dev, target], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0:
                mounted = True
        if not mounted:
            try:
                os.rmdir(target)
            except Exception:
                pass
            continue
        mnt = target

    idx += 1
    size_mb = size // 1048576
    lbl = raw_lbl or f"Диск_{letter}"
    print(f"{letter}|{dev}|{mnt}|{size_mb}|{lbl}")
PYEOF
