#!/bin/sh
# Auto-mounts external USB flash drives & secondary HDD/SSD partitions (NTFS/exFAT/FAT32/ext4) as D:, E:, F:, G:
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

raw = run(["lsblk", "-J", "-b", "-o", "NAME,TYPE,SIZE,FSTYPE,LABEL,MOUNTPOINT,PKNAME"])
if not raw:
    raise SystemExit(0)

try:
    data = json.loads(raw)
except Exception:
    raise SystemExit(0)

def iter_parts(nodes, parent_name=""):
    for n in nodes or []:
        t = n.get("type")
        name = n.get("name") or ""
        pk = n.get("pkname") or parent_name
        if t == "part":
            yield n, pk
        if n.get("children"):
            yield from iter_parts(n["children"], name)

os.makedirs("/media/kos27", exist_ok=True)
letters = ["D", "E", "F", "G"]
idx = 0

for node, pk in iter_parts(data.get("blockdevices", [])):
    fstype = (node.get("fstype") or "").strip().lower()
    if not fstype or fstype == "swap":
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
    # Skip EFI System Partition on boot disk
    if pk and pk == root_base and fstype == "vfat" and size < 268435456:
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
            for cmd in (["ntfs-3g", "-o", "rw,utf8", dev, target], ["mount", "-o", "ro", dev, target]):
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
            continue
        mnt = target

    idx += 1
    size_mb = size // 1048576
    lbl = (node.get("label") or "").replace("|", " ").strip() or f"Диск_{letter}"
    print(f"{letter}|{dev}|{mnt}|{size_mb}|{lbl}")
PYEOF
