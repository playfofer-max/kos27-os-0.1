#!/bin/sh
# Auto-mounts external USB flash drives & secondary HDD/SSD partitions (NTFS/exFAT/FAT32/ext4) as D:, E:, F:, G:
# Protects ALL EFI System Partitions, prevents mountpoint collisions, and tracks safely-ejected devices!
CMD="${1:-scan}"
EJECT_LIST="/tmp/kos27_ejected_devs"

if [ "${CMD}" = "eject" ] && [ -n "${2:-}" ]; then
    MNT="$2"
    SRC_DEV=$(findmnt -rn -o SOURCE -- "${MNT}" 2>/dev/null | head -n 1 || true)
    sync
    if ! umount "${MNT}" >/dev/null 2>&1; then
        echo "ERR|Диск занят: закройте открытые файлы на флешке"
        exit 1
    fi
    rmdir "${MNT}" >/dev/null 2>&1 || true
    if [ -n "${SRC_DEV}" ]; then
        if ! grep -Fxq "${SRC_DEV}" "${EJECT_LIST}" 2>/dev/null; then
            printf '%s\n' "${SRC_DEV}" >> "${EJECT_LIST}" 2>/dev/null || true
        fi
    fi
    echo "OK|Диск безопасно извлечён — можно вынимать USB"
    exit 0
fi

python3 - << 'PYEOF'
import json, os, subprocess

EJECT_LIST = "/tmp/kos27_ejected_devs"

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
            if not name.startswith(("loop", "sr", "zram", "ram")):
                yield n, name
        if children:
            yield from iter_mountable(children, name)

nodes = list(iter_mountable(data.get("blockdevices", [])))
present_devs = {f"/dev/{n.get('name')}" for n, _ in nodes if n.get("name")}

ejected = set()
if os.path.isfile(EJECT_LIST):
    try:
        with open(EJECT_LIST, "r", encoding="utf-8", errors="ignore") as ef:
            for ln in ef:
                d = ln.strip()
                if d and d in present_devs:
                    ejected.add(d)
        if ejected:
            with open(EJECT_LIST, "w", encoding="utf-8") as ef:
                for d in sorted(ejected):
                    ef.write(d + "\n")
        else:
            os.remove(EJECT_LIST)
    except OSError:
        pass

os.makedirs("/media/kos27", exist_ok=True)
LETTERS = ["D", "E", "F", "G"]
EFI_PARTTYPES = {"c12a7328-f81f-11d2-ba4b-00a0c93ec93b", "0xef", "ef"}
EFI_LABELS = {"efi", "system", "esp", "kos27_efi"}

used_letters = set()
candidates = []
for node, pk in nodes:
    fstype = (node.get("fstype") or "").strip().lower()
    if not fstype or fstype in ("swap", "crypto_luks", "lvm2_member"):
        continue
    name = node.get("name") or ""
    if not name:
        continue
    dev = f"/dev/{name}"
    if dev == root_dev or dev in ejected:
        continue
    try:
        size = int(node.get("size") or 0)
    except Exception:
        size = 0
    parttype = (node.get("parttype") or "").strip().lower()
    raw_lbl = (node.get("label") or "").replace("|", " ").strip()
    if parttype in EFI_PARTTYPES:
        continue
    if fstype == "vfat" and size < 314572800 and (pk == root_base or raw_lbl.lower() in EFI_LABELS):
        continue
    mnt = (node.get("mountpoint") or "").strip()
    assigned = ""
    if mnt.startswith("/media/kos27/") and len(mnt) == len("/media/kos27/") + 1 and mnt[-1] in LETTERS:
        assigned = mnt[-1]
        used_letters.add(assigned)
    candidates.append((dev, fstype, size, raw_lbl, mnt, assigned))

for dev, fstype, size, raw_lbl, mnt, assigned in candidates:
    letter = assigned
    if not letter:
        free_ls = [l for l in LETTERS if l not in used_letters]
        if not free_ls:
            break
        letter = free_ls[0]
        used_letters.add(letter)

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
            used_letters.discard(letter)
            continue
        mnt = target

    size_mb = size // 1048576
    lbl = raw_lbl or f"Диск_{letter}"
    print(f"{letter}|{dev}|{mnt}|{size_mb}|{lbl}")
PYEOF
