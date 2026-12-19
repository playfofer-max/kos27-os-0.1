#!/usr/bin/env python3
"""
KOS27 v20.5 Office Helper — Real Microsoft Excel (.xlsx) & PowerPoint (.pptx) Reader/Writer
Stdlib-only (zipfile + xml.etree.ElementTree), ZIP-bomb capped, atomic & exclusive creation.
Usage:
  kos27-office.py xlsx-load <path.xlsx>
  kos27-office.py xlsx-save <path.xlsx> <tsv_cp1251_file>
  kos27-office.py xlsx-new  <path.xlsx>
  kos27-office.py pptx-load <path.pptx>
  kos27-office.py pptx-save <path.pptx> <kpt_cp1251_file>
  kos27-office.py pptx-new  <path.pptx>
"""
import math
import os
import re
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile
from xml.sax.saxutils import escape as xml_esc

MAX_XML_BYTES = 4 * 1024 * 1024  # 4 MiB per XML entry (anti ZIP-bomb protection)


def col_to_idx(col_str: str) -> int:
    v = 0
    for ch in col_str.upper():
        if "A" <= ch <= "Z":
            v = v * 26 + (ord(ch) - ord("A") + 1)
    return v - 1


def idx_to_col(idx: int) -> str:
    s = ""
    n = idx + 1
    while n > 0:
        n, rem = divmod(n - 1, 26)
        s = chr(ord("A") + rem) + s
    return s


def read_zip_member_capped(zf: zipfile.ZipFile, name: str) -> bytes:
    with zf.open(name, "r") as f:
        data = f.read(MAX_XML_BYTES + 1)
    if len(data) > MAX_XML_BYTES:
        raise ValueError(f"XML entry {name} exceeds {MAX_XML_BYTES} bytes limit")
    return data


def atomic_zip_write(dst_path: str, entries: dict, exclusive: bool = False):
    dst_abs = os.path.abspath(dst_path)
    dst_dir = os.path.dirname(dst_abs)
    os.makedirs(dst_dir, exist_ok=True)
    fd, tmp_path = tempfile.mkstemp(prefix=".kos27_off_", suffix=".tmp", dir=dst_dir)
    os.close(fd)
    try:
        with zipfile.ZipFile(tmp_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for name, data in entries.items():
                zf.writestr(name, data.encode("utf-8") if isinstance(data, str) else data)
        os.chmod(tmp_path, 0o644)
        if exclusive:
            try:
                os.link(tmp_path, dst_abs)
                os.unlink(tmp_path)
            except OSError as e:
                if e.errno == getattr(os, "EEXIST", 17) or isinstance(e, FileExistsError):
                    raise
                ex_fd = os.open(dst_abs, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o644)
                try:
                    with os.fdopen(ex_fd, "wb") as dst_f, open(tmp_path, "rb") as src_f:
                        dst_f.write(src_f.read())
                except Exception:
                    try:
                        os.unlink(dst_abs)
                    except OSError:
                        pass
                    raise
                os.unlink(tmp_path)
        else:
            os.replace(tmp_path, dst_abs)
    except Exception:
        try:
            os.unlink(tmp_path)
        except OSError:
            pass
        raise


def build_xlsx_bytes(cells: list) -> dict:
    rows_map = {}
    for r, c, txt in cells:
        if not txt or r < 0 or r >= 20 or c < 0 or c >= 8:
            continue
        rows_map.setdefault(r, []).append((c, txt))

    row_xmls = []
    for r in sorted(rows_map.keys()):
        c_xmls = []
        for c, txt in sorted(rows_map[r], key=lambda x: x[0]):
            ref = f"{idx_to_col(c)}{r + 1}"
            if txt.startswith("="):
                raw_f = txt[1:]
                for ru_fn, en_fn in (
                    ("СУММ(", "SUM("), ("СРЗНАЧ(", "AVERAGE("), ("AVG(", "AVERAGE("),
                    ("МИН(", "MIN("), ("МАКС(", "MAX("), ("СЧЁТ(", "COUNT("), ("СЧЕТ(", "COUNT("),
                ):
                    raw_f = re.sub(re.escape(ru_fn), en_fn, raw_f, flags=re.I)
                expr = xml_esc(raw_f)
                c_xmls.append(f'<c r="{ref}"><f>{expr}</f></c>')
            else:
                norm = txt.replace(",", ".")
                is_num = False
                if "_" not in norm and not (len(norm) > 1 and norm[0] == "0" and norm[1].isdigit()):
                    try:
                        fv = float(norm)
                        is_num = math.isfinite(fv)
                    except ValueError:
                        is_num = False
                if is_num:
                    c_xmls.append(f'<c r="{ref}"><v>{xml_esc(norm)}</v></c>')
                else:
                    c_xmls.append(f'<c r="{ref}" t="inlineStr"><is><t>{xml_esc(txt)}</t></is></c>')
        row_xmls.append(f'<row r="{r + 1}">' + "".join(c_xmls) + "</row>")

    sheet_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">'
        "<sheetData>" + "".join(row_xmls) + "</sheetData></worksheet>"
    )
    wb_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" '
        'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">'
        '<sheets><sheet name="Лист1" sheetId="1" r:id="rId1"/></sheets></workbook>'
    )
    wb_rels = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/sheet1.xml"/>'
        "</Relationships>"
    )
    root_rels = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/>'
        "</Relationships>"
    )
    ct_xml = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
        '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
        '<Default Extension="xml" ContentType="application/xml"/>'
        '<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>'
        '<Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>'
        "</Types>"
    )
    return {
        "[Content_Types].xml": ct_xml,
        "_rels/.rels": root_rels,
        "xl/workbook.xml": wb_xml,
        "xl/_rels/workbook.xml.rels": wb_rels,
        "xl/worksheets/sheet1.xml": sheet_xml,
    }


def cmd_xlsx_load(path: str):
    if not os.path.isfile(path):
        sys.exit(1)
    with zipfile.ZipFile(path, "r") as zf:
        shared = []
        if "xl/sharedStrings.xml" in zf.namelist():
            root = ET.fromstring(read_zip_member_capped(zf, "xl/sharedStrings.xml"))
            for si in root:
                if si.tag.endswith("}si") or si.tag == "si":
                    shared.append("".join(t.text or "" for t in si.iter() if t.tag.endswith("}t") or t.tag == "t"))
        sheets = sorted(
            [n for n in zf.namelist() if re.match(r"xl/worksheets/sheet\d+\.xml$", n)],
            key=lambda s: int(re.search(r"(\d+)\.xml$", s).group(1)),
        )
        if not sheets:
            return
        root = ET.fromstring(read_zip_member_capped(zf, sheets[0]))
        for row in root.iter():
            if not (row.tag.endswith("}row") or row.tag == "row"):
                continue
            r_attr = row.attrib.get("r", "")
            r_idx = int(r_attr) - 1 if r_attr.isdigit() else 0
            c_fallback = 0
            for c in row:
                if not (c.tag.endswith("}c") or c.tag == "c"):
                    continue
                ref = c.attrib.get("r", "")
                m = re.match(r"([A-Za-z]+)(\d+)", ref)
                if m:
                    c_idx = col_to_idx(m.group(1))
                    r_cur = int(m.group(2)) - 1
                else:
                    c_idx = c_fallback
                    r_cur = r_idx
                c_fallback = c_idx + 1
                if r_cur < 0 or r_cur >= 20 or c_idx < 0 or c_idx >= 8:
                    continue
                tp = c.attrib.get("t", "")
                f_txt = ""
                v_txt = ""
                for ch in c:
                    if (ch.tag.endswith("}f") or ch.tag == "f") and ch.text:
                        f_txt = "=" + ch.text.strip()
                    elif (ch.tag.endswith("}v") or ch.tag == "v") and ch.text:
                        v_txt = ch.text.strip()
                if f_txt:
                    val = f_txt
                elif tp == "inlineStr":
                    val = "".join(t.text or "" for t in c.iter() if t.tag.endswith("}t") or t.tag == "t")
                elif tp == "s" and v_txt.isdigit() and int(v_txt) < len(shared):
                    val = shared[int(v_txt)]
                else:
                    val = v_txt
                val = val.replace("\r", " ").replace("\n", " ").replace("|", " ").strip()
                if val:
                    print(f"{r_cur}|{c_idx}|{val[:46]}")


def cmd_xlsx_save(dst_path: str, tsv_path: str):
    cells = []
    with open(tsv_path, "rb") as f:
        raw = f.read().decode("cp1251", errors="replace")
    for ln in raw.splitlines():
        parts = ln.split("|", 2)
        if len(parts) == 3 and parts[0].isdigit() and parts[1].isdigit():
            cells.append((int(parts[0]), int(parts[1]), parts[2]))
    atomic_zip_write(dst_path, build_xlsx_bytes(cells), exclusive=False)
    print("OK")


def cmd_xlsx_new(dst_path: str):
    demo = [
        (0, 0, "Наименование"), (0, 1, "Кол-во"), (0, 2, "Цена"), (0, 3, "Сумма"),
        (1, 0, "Товар 1"),      (1, 1, "2"),      (1, 2, "500"),  (1, 3, "=B2*C2"),
        (2, 0, "Товар 2"),      (2, 1, "3"),      (2, 2, "250"),  (2, 3, "=B3*C3"),
        (3, 0, "Итого:"),       (3, 1, "=SUM(B2:B3)"),            (3, 3, "=SUM(D2:D3)"),
    ]
    atomic_zip_write(dst_path, build_xlsx_bytes(demo), exclusive=True)
    print("OK")


def build_pptx_entries(slides: list) -> dict:
    if not slides:
        slides = [(0, 0, ["Новая презентация KOS27", "Подзаголовок", "", "", ""])]
    entries = {}
    sld_ids = []
    wb_rels = []
    ct_ov = [
        '<Override PartName="/ppt/presentation.xml" ContentType="application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml"/>',
    ]
    for idx, (_th, _ly, fields) in enumerate(slides, 1):
        title = fields[0] if len(fields) > 0 else ""
        body_lines = [f for f in fields[1:] if f.strip()]
        paras = []
        if title:
            paras.append(f'<a:p><a:r><a:rPr lang="ru-RU" sz="2800" b="1"/><a:t>{xml_esc(title)}</a:t></a:r></a:p>')
        for bl in body_lines:
            paras.append(f'<a:p><a:r><a:rPr lang="ru-RU" sz="1800"/><a:t>{xml_esc(bl)}</a:t></a:r></a:p>')
        if not paras:
            paras.append("<a:p><a:endParaRPr/></a:p>")
        slide_xml = (
            '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
            '<p:sld xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" '
            'xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main">'
            "<p:cSld><p:spTree>"
            '<p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr>'
            "<p:grpSpPr/>"
            "<p:sp>"
            '<p:nvSpPr><p:cNvPr id="2" name="TextBox"/><p:cNvSpPr txBox="1"/><p:nvPr/></p:nvSpPr>'
            '<p:spPr><a:xfrm><a:off x="685800" y="685800"/><a:ext cx="7772400" cy="5486400"/></a:xfrm>'
            '<a:prstGeom prst="rect"><a:avLst/></a:prstGeom></p:spPr>'
            "<p:txBody><a:bodyPr/><a:lstStyle/>" + "".join(paras) + "</p:txBody>"
            "</p:sp></p:spTree></p:cSld></p:sld>"
        )
        entries[f"ppt/slides/slide{idx}.xml"] = slide_xml
        sld_ids.append(f'<p:sldId id="{255 + idx}" r:id="rId{idx}"/>')
        wb_rels.append(
            f'<Relationship Id="rId{idx}" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/slide" Target="slides/slide{idx}.xml"/>'
        )
        ct_ov.append(
            f'<Override PartName="/ppt/slides/slide{idx}.xml" ContentType="application/vnd.openxmlformats-officedocument.presentationml.slide+xml"/>'
        )

    entries["ppt/presentation.xml"] = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<p:presentation xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main" '
        'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">'
        "<p:sldIdLst>" + "".join(sld_ids) + "</p:sldIdLst>"
        '<p:sldSz cx="9144000" cy="6858000" type="screen4x3"/>'
        '<p:notesSz cx="6858000" cy="9144000"/></p:presentation>'
    )
    entries["ppt/_rels/presentation.xml.rels"] = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        + "".join(wb_rels) + "</Relationships>"
    )
    entries["_rels/.rels"] = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="ppt/presentation.xml"/>'
        "</Relationships>"
    )
    entries["[Content_Types].xml"] = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
        '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
        '<Default Extension="xml" ContentType="application/xml"/>'
        + "".join(ct_ov) + "</Types>"
    )
    return entries


def cmd_pptx_load(path: str):
    if not os.path.isfile(path):
        sys.exit(1)
    slides = []
    with zipfile.ZipFile(path, "r") as zf:
        snames = sorted(
            [n for n in zf.namelist() if re.match(r"ppt/slides/slide\d+\.xml$", n)],
            key=lambda s: int(re.search(r"(\d+)\.xml$", s).group(1)),
        )
        for sidx, sn in enumerate(snames[:12]):
            root = ET.fromstring(read_zip_member_capped(zf, sn))
            lines = []
            for p in root.iter():
                if p.tag.endswith("}p") or p.tag == "p":
                    txt = "".join(t.text or "" for t in p.iter() if t.tag.endswith("}t") or t.tag == "t").strip()
                    if txt:
                        lines.append(txt.replace("\r", " ").replace("\n", " ")[:72])
            fields = (lines + ["", "", "", "", ""])[:5]
            slides.append((sidx % 6, 0 if sidx == 0 else 1, fields))
    if not slides:
        slides = [(0, 0, ["Пустая презентация", "", "", "", ""])]
    print(f"KPT1 {len(slides)}")
    for th, ly, fields in slides:
        print(f"SLIDE {th} {ly}")
        for fl in fields:
            print(fl)


def cmd_pptx_save(dst_path: str, kpt_path: str):
    with open(kpt_path, "rb") as f:
        lines = f.read().decode("cp1251", errors="replace").splitlines()
    slides = []
    i = 1
    while i < len(lines) and len(slides) < 12:
        if lines[i].startswith("SLIDE "):
            parts = lines[i].split()
            th = int(parts[1]) if len(parts) > 1 and parts[1].isdigit() else 0
            ly = int(parts[2]) if len(parts) > 2 and parts[2].isdigit() else 1
            fields = [lines[i + 1 + k] if (i + 1 + k) < len(lines) else "" for k in range(5)]
            slides.append((th, ly, fields))
            i += 6
        else:
            i += 1
    atomic_zip_write(dst_path, build_pptx_entries(slides), exclusive=False)
    print("OK")


def cmd_pptx_new(dst_path: str):
    slides = [
        (0, 0, ["Новая презентация KOS27", "Создано на рабочем столе", "Нажмите на текст, чтобы изменить его", "", ""]),
        (2, 1, ["Слайд 2", "Пункт 1", "Пункт 2", "Пункт 3", ""]),
    ]
    atomic_zip_write(dst_path, build_pptx_entries(slides), exclusive=True)
    print("OK")


def main():
    if len(sys.argv) < 3:
        sys.exit(1)
    cmd = sys.argv[1]
    try:
        if cmd == "xlsx-load":
            cmd_xlsx_load(sys.argv[2])
        elif cmd == "xlsx-save" and len(sys.argv) >= 4:
            cmd_xlsx_save(sys.argv[2], sys.argv[3])
        elif cmd == "xlsx-new":
            cmd_xlsx_new(sys.argv[2])
        elif cmd == "pptx-load":
            cmd_pptx_load(sys.argv[2])
        elif cmd == "pptx-save" and len(sys.argv) >= 4:
            cmd_pptx_save(sys.argv[2], sys.argv[3])
        elif cmd == "pptx-new":
            cmd_pptx_new(sys.argv[2])
        else:
            sys.exit(1)
    except Exception:
        sys.exit(1)


if __name__ == "__main__":
    main()
