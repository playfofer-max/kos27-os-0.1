#!/usr/bin/env python3
"""
KOS27 v20.1 USB Antivirus & VirusTotal API v3 Scanner
Usage:
  kos27-av.py scan <dir> [api_key] [--mock-vt-json <file>]
  kos27-av.py quarantine <file_path>
  kos27-av.py check-key <api_key>
"""
import hashlib
import json
import os
import re
import shutil
import sys
import time
import urllib.error
import urllib.request

KEY_PATHS = (
    "/var/lib/kos27/drive_c/vt_api_key.txt",
    "/var/lib/kos27/vt_api_key.txt",
)
QUAR_DIR = "/var/lib/kos27/quarantine"

RISKY_EXTS = {
    ".exe", ".msi", ".dll", ".bat", ".cmd", ".vbs", ".vbe", ".js", ".jse",
    ".ps1", ".scr", ".pif", ".com", ".jar", ".sh", ".apk", ".lnk", ".hta",
    ".docm", ".xlsm", ".pptm", ".reg", ".inf", ".elf", ".deb", ".py",
}
DOC_EXTS = {".pdf", ".doc", ".docx", ".xls", ".xlsx", ".jpg", ".png", ".txt", ".mp3", ".mp4"}
EXEC_EXTS = {".exe", ".scr", ".com", ".bat", ".cmd", ".vbs", ".pif", ".ps1", ".hta", ".js"}

EICAR_SIG = b"X5O!P%@AP[4\\PZX54(P^)7CC)7}$EICAR-STANDARD-ANTIVIRUS-TEST-FILE!$H+H*"
MAX_SCAN_FILES = 40
MAX_HASH_BYTES = 40 * 1024 * 1024  # 40 MiB exact full-file SHA-256 limit


def load_saved_key() -> str:
    for kp in KEY_PATHS:
        try:
            if os.path.isfile(kp):
                with open(kp, "r", encoding="utf-8", errors="ignore") as f:
                    k = f.read().strip()
                if len(k) >= 32:
                    return k
        except Exception:
            pass
    return ""


def clean_field(s: str) -> str:
    return s.replace("|", " ").replace("\r", " ").replace("\n", " ").strip()


def read_head_only(path: str) -> bytes:
    with open(path, "rb") as f:
        return f.read(8192)


def sha256_and_head(path: str):
    """Returns (sha256_hex_or_empty, head_bytes, too_large_bool).
    Files strictly exceeding MAX_HASH_BYTES are NEVER partially hashed as SHA-256!"""
    st_size = os.path.getsize(path)
    if st_size > MAX_HASH_BYTES:
        return "", read_head_only(path), True

    h = hashlib.sha256()
    head = b""
    total = 0
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            if not head:
                head = chunk[:8192]
            total += len(chunk)
            if total > MAX_HASH_BYTES:
                # File grew past 40 MiB while reading -> refuse partial SHA-256!
                return "", head, True
            h.update(chunk)
    return h.hexdigest(), head, False


def local_heuristic_check(rel_path: str, base_name: str, head: bytes):
    low = base_name.lower()
    if EICAR_SIG in head:
        return "INFECTED", "Обнаружен тест-вирус EICAR-Test-File!"
    if low == "autorun.inf":
        txt = head.decode("latin-1", errors="ignore").lower()
        if "open=" in txt or "shellexecute=" in txt or ".exe" in txt or ".vbs" in txt:
            return "INFECTED", "Опасный автозапуск USB (autorun.inf)!"
        return "WARN", "Файл autorun.inf на флешке"
    parts = low.split(".")
    if len(parts) >= 3:
        ext1 = "." + parts[-2]
        ext2 = "." + parts[-1]
        if ext1 in DOC_EXTS and ext2 in EXEC_EXTS:
            return "INFECTED", f"Маскировка вируса (двойное расширение {ext1}{ext2})!"
    if base_name.startswith(".") and any(low.endswith(e) for e in EXEC_EXTS):
        return "WARN", "Скрытый исполняемый файл на USB"
    if low.endswith((".bat", ".cmd", ".ps1", ".vbs", ".js", ".sh")):
        txt = head.decode("utf-8", errors="ignore").lower()
        if any(tok in txt for tok in ("-encodedcommand", "downloadstring(", "invoke-expression", "frombase64string", "wscript.shell", "curl | sh", "wget -qo-")):
            return "WARN", "Подозрительный скрипт загрузки/выполнения"
    return "CLEAN", ""


def parse_vt_stats(data):
    """Shared parser for both live VirusTotal API v3 and mock responses.
    Empty or missing last_analysis_stats is ALWAYS UNKNOWN, never fake 0/70!"""
    if not isinstance(data, dict):
        return "UNKNOWN", "VirusTotal: некорректный ответ"
    stats = data.get("data", {}).get("attributes", {}).get("last_analysis_stats")
    if not isinstance(stats, dict) or not stats:
        return "UNKNOWN", "VirusTotal: нет статистики анализа"
    try:
        mal = int(stats.get("malicious", 0) or 0)
        sus = int(stats.get("suspicious", 0) or 0)
        tot = sum(int(v or 0) for v in stats.values())
    except (ValueError, TypeError):
        return "UNKNOWN", "VirusTotal: некорректная статистика"
    if tot <= 0:
        return "UNKNOWN", "VirusTotal: статистика анализа пуста"
    if mal > 0:
        return "INFECTED", f"VirusTotal: {mal}/{tot} угроз!"
    if sus > 0:
        return "WARN", f"VirusTotal: подозрительно ({sus}/{tot})"
    return "CLEAN", f"VirusTotal: чисто (0/{tot})"


def query_virustotal(sha256: str, api_key: str, mock_map=None):
    if not sha256:
        return "UNKNOWN", "Хеш SHA-256 отсутствует"
    if mock_map is not None:
        data = mock_map.get(sha256)
        if data is None:
            return "UNKNOWN", "Нет в базе VirusTotal (новый файл)"
        return parse_vt_stats(data)

    url = f"https://www.virustotal.com/api/v3/files/{sha256}"
    req = urllib.request.Request(
        url,
        headers={
            "x-apikey": api_key,
            "Accept": "application/json",
            "User-Agent": "KOS27-AV/20.1",
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=6) as resp:
            raw = resp.read(262144).decode("utf-8", errors="ignore")
        data = json.loads(raw)
        return parse_vt_stats(data)
    except urllib.error.HTTPError as e:
        if e.code == 404:
            return "UNKNOWN", "Не найден в базе VirusTotal (хеш неизвестен)"
        if e.code == 401 or e.code == 403:
            return "KEYERR", "Неверный API-ключ VirusTotal (HTTP 401)"
        if e.code == 429:
            return "LIMIT", "Лимит VirusTotal (4 запроса/мин) - ждём/локально"
        return "NETERR", f"Ошибка VirusTotal (HTTP {e.code})"
    except Exception:
        return "NETERR", "Нет связи с VirusTotal (проверено локально)"


def collect_target_files(root_dir: str):
    """Uses os.scandir() to avoid redundant stat/islink syscalls on slow USB/HDD."""
    risky = []
    others = []
    skip_dirs = {"System Volume Information", "$RECYCLE.BIN", ".Trash-1000", "node_modules"}
    root_dir = os.path.abspath(root_dir)

    def walk_dir(cur_dir: str, depth: int):
        try:
            entries = sorted(os.scandir(cur_dir), key=lambda e: e.name)
        except OSError:
            return
        subdirs = []
        for ent in entries:
            if len(risky) >= MAX_SCAN_FILES:
                return
            try:
                if ent.is_symlink():
                    continue
                if ent.is_dir(follow_symlinks=False):
                    if depth < 3 and ent.name not in skip_dirs:
                        subdirs.append(ent.path)
                    continue
                if not ent.is_file(follow_symlinks=False):
                    continue
                sz = ent.stat(follow_symlinks=False).st_size
            except OSError:
                continue
            if sz <= 0:
                continue
            fn = ent.name
            rel = os.path.relpath(ent.path, root_dir)
            ext = os.path.splitext(fn)[1].lower()
            if ext in RISKY_EXTS or fn.lower() == "autorun.inf":
                risky.append((ent.path, rel, fn, sz))
            elif len(others) < 12 and sz <= 10 * 1024 * 1024:
                others.append((ent.path, rel, fn, sz))
        for sd in subdirs:
            if len(risky) >= MAX_SCAN_FILES:
                return
            walk_dir(sd, depth + 1)

    walk_dir(root_dir, 0)
    return risky if risky else others[:10]


def cmd_quarantine(path: str):
    if not path or not os.path.isfile(path):
        print("ERR|Файл не найден")
        sys.exit(1)
    os.makedirs(QUAR_DIR, exist_ok=True)
    base = os.path.basename(path)
    ts_ms = int(time.time() * 1000)
    dst = os.path.join(QUAR_DIR, f"{ts_ms}_{os.getpid()}_{base}.quar")
    try:
        shutil.move(path, dst)
        os.chmod(dst, 0o000)
        print(f"OK|Изолирован в карантин: {clean_field(base)}")
    except Exception as e:
        print(f"ERR|Не удалось переместить: {clean_field(str(e))}")
        sys.exit(1)


def cmd_scan(target_dir: str, api_key: str, mock_vt_path: str = ""):
    if not os.path.isdir(target_dir):
        print("ERR|Папка или флешка не найдена", flush=True)
        sys.exit(1)

    if not api_key:
        api_key = load_saved_key()

    mock_map = None
    if mock_vt_path and os.path.isfile(mock_vt_path):
        with open(mock_vt_path, "r", encoding="utf-8") as mf:
            mock_map = json.load(mf)

    files = collect_target_files(target_dir)
    total = len(files)
    if total == 0:
        print("SUM|0|0|0|0|Подходящих для выборочной проверки файлов не найдено", flush=True)
        return

    infected = 0
    warns = 0
    vt_checked = 0
    vt_aborted = False
    vt_mode = "VirusTotal API v3" if (api_key or mock_map is not None) else "Локально + SHA-256 (ключ VT не задан)"

    for idx, (full, rel, base, _sz) in enumerate(files, 1):
        print(f"PROG|{idx}|{total}|{clean_field(base)}", flush=True)
        try:
            sha, head, too_large = sha256_and_head(full)
        except Exception as e:
            warns += 1
            err_txt = clean_field(f"Не удалось прочитать файл ({e})")
            print(f"ITEM|WARN|{clean_field(rel)}||{err_txt}", flush=True)
            continue

        st, detail = local_heuristic_check(rel, base, head)

        if too_large:
            # Files > 40 MiB: local head check only, NO partial SHA-256, NO VirusTotal request!
            if st == "CLEAN":
                st = "WARN"
                detail = "Файл > 40 МиБ: проверены первые 8 КиБ (без SHA-256/VT)"
            elif st == "WARN":
                detail = f"{detail}; файл > 40 МиБ (без SHA-256/VT)"
            else:
                detail = f"{detail} (файл > 40 МиБ)"
        elif (api_key or mock_map is not None) and not vt_aborted and vt_checked < 12:
            vst, vdet = query_virustotal(sha, api_key, mock_map=mock_map)
            if vst == "INFECTED":
                st = "INFECTED"
                detail = vdet
                vt_checked += 1
            elif vst == "WARN":
                if st != "INFECTED":
                    st = "WARN"
                detail = f"{detail}; {vdet}" if detail else vdet
                vt_checked += 1
            elif vst == "CLEAN":
                if st == "CLEAN":
                    detail = vdet
                else:
                    detail = f"{detail} ({vdet})"
                vt_checked += 1
            elif vst == "UNKNOWN":
                if st == "CLEAN":
                    detail = vdet
                vt_checked += 1
            elif vst in ("KEYERR", "NETERR", "LIMIT"):
                vt_aborted = True
                vt_mode = vdet
                if st == "CLEAN":
                    detail = f"Локально: чисто ({vdet})"
        else:
            if st == "CLEAN":
                detail = f"Локально: чисто (SHA256: {sha[:12]}...)"

        if st == "INFECTED":
            infected += 1
        elif st == "WARN":
            warns += 1

        print(f"ITEM|{st}|{clean_field(rel)}|{sha}|{clean_field(detail)}", flush=True)

    print(f"SUM|{total}|{infected}|{warns}|{vt_checked}|{clean_field(vt_mode)}", flush=True)


def main():
    if len(sys.argv) < 2:
        print("ERR|Нет команды")
        sys.exit(1)
    cmd = sys.argv[1]
    if cmd == "scan" and len(sys.argv) >= 3:
        target = sys.argv[2]
        api_key = ""
        mock_path = ""
        i = 3
        while i < len(sys.argv):
            if sys.argv[i] == "--mock-vt-json" and i + 1 < len(sys.argv):
                mock_path = sys.argv[i + 1]
                i += 2
            else:
                if not api_key:
                    api_key = sys.argv[i].strip()
                i += 1
        cmd_scan(target, api_key, mock_path)
        return
    if cmd == "quarantine" and len(sys.argv) >= 3:
        cmd_quarantine(sys.argv[2])
        return
    if cmd == "check-key" and len(sys.argv) >= 3:
        k = sys.argv[2].strip()
        if re.fullmatch(r"[0-9a-fA-F]{64}", k):
            print("OK|Формат ключа VirusTotal верный (64 hex)")
        else:
            print("ERR|Ключ VirusTotal должен содержать 64 hex-символа")
            sys.exit(1)
        return
    print("ERR|Неизвестная команда")
    sys.exit(1)


if __name__ == "__main__":
    main()
