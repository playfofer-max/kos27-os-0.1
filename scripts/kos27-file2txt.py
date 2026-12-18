#!/usr/bin/env python3
"""Universal Office/Document/UTF-8/Binary extractor for KOS27 Notepad (outputs clean CP1251 text)."""
import sys, os, re, zipfile, xml.etree.ElementTree as ET

def extract_docx(path):
    out = []
    with zipfile.ZipFile(path, "r") as zf:
        data = zf.read("word/document.xml")
    root = ET.fromstring(data)
    for p in root.iter():
        if p.tag.endswith("}p"):
            txt = "".join(t.text or "" for t in p.iter() if t.tag.endswith("}t"))
            if txt.strip():
                out.append(txt.strip())
    return "\n".join(out)

def extract_pptx(path):
    out = []
    with zipfile.ZipFile(path, "r") as zf:
        slides = sorted([n for n in zf.namelist() if re.match(r"ppt/slides/slide\d+\.xml$", n)])
        for idx, sn in enumerate(slides, 1):
            root = ET.fromstring(zf.read(sn))
            lines = [t.text.strip() for t in root.iter() if t.tag.endswith("}t") and t.text and t.text.strip()]
            if lines:
                out.append(f"=== Слайд {idx} ===")
                out.extend(lines)
    return "\n".join(out)

def extract_xlsx(path):
    out = []
    with zipfile.ZipFile(path, "r") as zf:
        shared = []
        if "xl/sharedStrings.xml" in zf.namelist():
            sr = ET.fromstring(zf.read("xl/sharedStrings.xml"))
            for si in sr.iter():
                if si.tag.endswith("}si"):
                    shared.append("".join(t.text or "" for t in si.iter() if t.tag.endswith("}t")))
        sheets = sorted(
            [n for n in zf.namelist() if re.match(r"xl/worksheets/sheet\d+\.xml$", n)],
            key=lambda s: int(re.search(r"(\d+)\.xml$", s).group(1))
        )
        for idx, sh in enumerate(sheets[:3], 1):
            out.append(f"=== Лист {idx} ===")
            root = ET.fromstring(zf.read(sh))
            for row in root.iter():
                if row.tag.endswith("}row") or row.tag == "row":
                    vals = []
                    for c in row:
                        if not (c.tag.endswith("}c") or c.tag == "c"):
                            continue
                        tp = c.attrib.get("t", "")
                        v = ""
                        if tp == "inlineStr":
                            v = "".join(t.text or "" for t in c.iter() if t.tag.endswith("}t") or t.tag == "t")
                        else:
                            for ch in c:
                                if (ch.tag.endswith("}v") or ch.tag == "v") and ch.text:
                                    v = ch.text
                            if tp == "s" and v.isdigit() and int(v) < len(shared):
                                v = shared[int(v)]
                        if v:
                            vals.append(v)
                    if vals:
                        out.append(" | ".join(vals))
    return "\n".join(out)

def extract_odt(path):
    with zipfile.ZipFile(path, "r") as zf:
        root = ET.fromstring(zf.read("content.xml"))
    out = []
    for el in root.iter():
        if el.tag.endswith("}p") or el.tag.endswith("}h"):
            t = "".join(el.itertext()).strip()
            if t:
                out.append(t)
    return "\n".join(out)

def extract_rtf(path):
    raw = open(path, "rb").read(65536).decode("cp1251", errors="ignore")
    def _u_rep(m):
        code = int(m.group(1))
        if code < 0: code += 65536
        return chr(code) if 0 <= code <= 0x10FFFF else ""
    txt = re.sub(r"\\u(-?\d+)\??", _u_rep, raw)
    txt = re.sub(r"\\'[0-9a-fA-F]{2}", lambda m: bytes.fromhex(m.group(0)[2:]).decode("cp1251", errors="ignore"), txt)
    txt = re.sub(r"\\par\b", "\n", txt)
    txt = re.sub(r"\\[a-zA-Z]+-?\d* ?", "", txt)
    txt = txt.replace("{", "").replace("}", "")
    return "\n".join(ln.strip() for ln in txt.splitlines() if ln.strip())

def format_hex_preview(path, raw):
    sz = os.path.getsize(path)
    out = [f"Бинарный файл: {os.path.basename(path)} ({sz} байт)", "-" * 54]
    for off in range(0, min(len(raw), 512), 16):
        chunk = raw[off:off+16]
        hx = " ".join(f"{b:02X}" for b in chunk)
        asc = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        out.append(f"{off:04X}: {hx:<47} {asc}")
    return "\n".join(out)

def main():
    if len(sys.argv) < 3:
        sys.exit(1)
    src, dst = sys.argv[1], sys.argv[2]
    low = src.lower()
    text = ""
    readonly = False
    try:
        if low.endswith(".docx"):
            text = extract_docx(src); readonly = True
        elif low.endswith(".pptx"):
            text = extract_pptx(src); readonly = True
        elif low.endswith(".xlsx"):
            text = extract_xlsx(src); readonly = True
        elif low.endswith((".odt", ".ods", ".odp")):
            text = extract_odt(src); readonly = True
        elif low.endswith(".rtf"):
            text = extract_rtf(src); readonly = True
        else:
            raw = open(src, "rb").read(16384)
            if b"\x00" in raw:
                text = format_hex_preview(src, raw); readonly = True
            else:
                try:
                    text = raw.decode("utf-8")
                except UnicodeDecodeError:
                    text = raw.decode("cp1251", errors="replace")
    except Exception as e:
        text = f"Не удалось прочитать файл ({os.path.basename(src)}): {e}"; readonly = True

    if not text.strip():
        text = f"(Файл {os.path.basename(src)} пустой или не содержит текста)"
    if len(text) > 3900:
        readonly = True
    cp_bytes = text[:3900].encode("cp1251", errors="replace")
    with open(dst, "wb") as f:
        f.write(cp_bytes)
    print("OK|RO" if readonly else "OK|RW")

if __name__ == "__main__":
    main()
