#!/usr/bin/env python3
"""
KOS27 v20.5 Cyrillic-Safe A4 Print Renderer for CUPS / Panasonic KX-MB1500
Uses python3-pil + DejaVuSans (already installed in KOS27) so Russian text NEVER garbles!
Usage:
  kos27-render-print.py test-page <out.pdf>
  kos27-render-print.py text <in_file> <out.pdf>
"""
import datetime
import os
import subprocess
import sys
import textwrap
from PIL import Image, ImageDraw, ImageFont

PAGE_W, PAGE_H = 1654, 2339  # A4 at 200 DPI (crisp on 600 DPI laser KX-MB1500)
MARGIN_X, MARGIN_Y = 120, 120
MAX_PAGES = 20

FONT_CANDIDATES = (
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
)
FONT_BOLD_CANDIDATES = (
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
)


def load_font(size: int, bold: bool = False):
    cands = FONT_BOLD_CANDIDATES if bold else FONT_CANDIDATES
    for fp in cands:
        if os.path.isfile(fp):
            try:
                return ImageFont.truetype(fp, size)
            except Exception:
                pass
    return ImageFont.load_default()


def render_test_page(out_pdf: str):
    im = Image.new("RGB", (PAGE_W, PAGE_H), (255, 255, 255))
    dr = ImageDraw.Draw(im)
    f_h1 = load_font(52, bold=True)
    f_h2 = load_font(34, bold=True)
    f_tx = load_font(28, bold=False)

    # Outer crisp border
    dr.rectangle([80, 80, PAGE_W - 80, PAGE_H - 80], outline=(0, 0, 0), width=4)
    dr.rectangle([100, 100, PAGE_W - 100, 240], fill=(20, 48, 100))
    dr.text((140, 132), "KOS27 v20.5  —  Пробная страница печати", fill=(255, 255, 255), font=f_h1)

    now_s = datetime.datetime.now().strftime("%d.%m.%Y  %H:%M:%S")
    lines = [
        ("Модель принтера:", "Panasonic KX-MB1500 (CUPS / mccgdi / A4 600 DPI)"),
        ("Система:", "KOS27 v20.5  (HP ProBook 420 G2 — Intel Core i5-5200U)"),
        ("Дата и время:", now_s),
        ("Проверка кириллицы:", "Съешь же ещё этих мягких французских булок, да выпей чаю."),
        ("Проверка цифр/знаков:", "0123456789  !@#$%^&*()-_=+[]{}|;:'\",.<>?/№"),
    ]
    y = 300
    for k, v in lines:
        dr.text((140, y), k, fill=(0, 0, 0), font=f_h2)
        dr.text((140, y + 46), v, fill=(30, 30, 30), font=f_tx)
        y += 120

    # Grayscale & laser sharpness calibration bars
    dr.text((140, y + 20), "Тест градаций серого и чёткости лазерной печати:", fill=(0, 0, 0), font=f_h2)
    y += 80
    for i in range(8):
        g = int(i * 32)
        x0 = 140 + i * 170
        dr.rectangle([x0, y, x0 + 150, y + 110], fill=(g, g, g), outline=(0, 0, 0), width=2)
    y += 160
    for step in (2, 4, 8):
        for lx in range(140, PAGE_W - 140, step * 4):
            dr.line([(lx, y), (lx, y + 50)], fill=(0, 0, 0), width=step)
        y += 75

    dr.line([(140, PAGE_H - 220), (PAGE_W - 140, PAGE_H - 220)], fill=(0, 0, 0), width=2)
    dr.text((140, PAGE_H - 190), "Если текст выше читается чётко — драйвер Panasonic KX-MB1500 работает исправно!", fill=(0, 0, 0), font=f_tx)

    im.save(out_pdf, "PDF", resolution=200.0)
    print("OK")


def read_text_auto(path: str) -> str:
    low = path.lower()
    if low.endswith(".xlsx"):
        off_py = "/usr/local/bin/kos27-office.py"
        if not os.path.isfile(off_py):
            off_py = os.path.join(os.path.dirname(os.path.abspath(__file__)), "kos27-office.py")
        if os.path.isfile(off_py):
            r = subprocess.run(["python3", off_py, "xlsx-load", path], capture_output=True, text=True)
            if r.returncode == 0 and r.stdout.strip():
                grid = {}
                max_r, max_c = 0, 0
                for ln in r.stdout.splitlines():
                    p = ln.split("|", 2)
                    if len(p) == 3 and p[0].isdigit() and p[1].isdigit():
                        rr, cc = int(p[0]), int(p[1])
                        grid[(rr, cc)] = p[2]
                        if rr > max_r:
                            max_r = rr
                        if cc > max_c:
                            max_c = cc
                import re as _re
                def _eval_cell(rr, cc, depth=0):
                    raw_v = grid.get((rr, cc), "")
                    if not raw_v.startswith("=") or depth > 6:
                        return raw_v
                    ex = raw_v[1:].strip()
                    m_fn = _re.match(r"^(SUM|AVG|AVERAGE|MIN|MAX|COUNT|СУММ|СРЗНАЧ|МИН|МАКС|СЧ[ЕЁ]Т)\(([A-Za-z]+\d+):([A-Za-z]+\d+)\)$", ex, _re.I)
                    def _ref_rc(ref_s):
                        mr = _re.match(r"^([A-Za-z]+)(\d+)$", ref_s)
                        if not mr: return None
                        cv = 0
                        for ch in mr.group(1).upper(): cv = cv * 26 + (ord(ch) - ord("A") + 1)
                        return int(mr.group(2)) - 1, cv - 1
                    def _num(rr2, cc2):
                        try: return float(str(_eval_cell(rr2, cc2, depth + 1)).replace(",", "."))
                        except Exception: return 0.0
                    if m_fn:
                        fn_n = m_fn.group(1).upper()
                        p1, p2 = _ref_rc(m_fn.group(2)), _ref_rc(m_fn.group(3))
                        if p1 and p2:
                            vals = [_num(r2, c2) for r2 in range(min(p1[0], p2[0]), max(p1[0], p2[0]) + 1)
                                    for c2 in range(min(p1[1], p2[1]), max(p1[1], p2[1]) + 1)
                                    if grid.get((r2, c2), "")]
                            if fn_n in ("SUM", "СУММ"): res = sum(vals)
                            elif fn_n in ("AVG", "AVERAGE", "СРЗНАЧ"): res = (sum(vals) / len(vals)) if vals else 0.0
                            elif fn_n in ("MIN", "МИН"): res = min(vals) if vals else 0.0
                            elif fn_n in ("MAX", "МАКС"): res = max(vals) if vals else 0.0
                            else: res = float(len(vals))
                            return f"{res:g}"
                    m_bi = _re.match(r"^([A-Za-z]+\d+|\d+(?:\.\d+)?)\s*([+\-*/])\s*([A-Za-z]+\d+|\d+(?:\.\d+)?)$", ex)
                    if m_bi:
                        def _op(tok):
                            rc = _ref_rc(tok)
                            return _num(rc[0], rc[1]) if rc else float(tok)
                        a, op, b = _op(m_bi.group(1)), m_bi.group(2), _op(m_bi.group(3))
                        if op == "+": return f"{a + b:g}"
                        if op == "-": return f"{a - b:g}"
                        if op == "*": return f"{a * b:g}"
                        if op == "/" and abs(b) > 1e-12: return f"{a / b:g}"
                    return raw_v
                out = [f"Таблица Excel: {os.path.basename(path)}", "=" * 64]
                for rr in range(max_r + 1):
                    row_s = [f"{_eval_cell(rr, cc):<16}" for cc in range(max_c + 1)]
                    out.append(" | ".join(row_s).rstrip())
                return "\n".join(out)
    elif low.endswith(".pptx"):
        off_py = "/usr/local/bin/kos27-office.py"
        if not os.path.isfile(off_py):
            off_py = os.path.join(os.path.dirname(os.path.abspath(__file__)), "kos27-office.py")
        if os.path.isfile(off_py):
            r = subprocess.run(["python3", off_py, "pptx-load", path], capture_output=True, text=True)
            if r.returncode == 0 and r.stdout.strip():
                lines = r.stdout.splitlines()
                out = [f"Презентация PowerPoint: {os.path.basename(path)}", "=" * 64]
                snum = 0
                for ln in lines[1:]:
                    if ln.startswith("SLIDE "):
                        snum += 1
                        out.append(f"\n--- Слайд {snum} ---")
                    elif ln.strip():
                        out.append(ln)
                return "\n".join(out)

    elif low.endswith((".docx", ".odt", ".ods", ".odp", ".rtf")):
        f2t = "/usr/local/bin/kos27-file2txt.py"
        if not os.path.isfile(f2t):
            f2t = os.path.join(os.path.dirname(os.path.abspath(__file__)), "kos27-file2txt.py")
        if os.path.isfile(f2t):
            import tempfile
            fd, ttxt = tempfile.mkstemp(prefix="kos27_prn_", suffix=".txt")
            os.close(fd)
            try:
                r = subprocess.run(["python3", f2t, path, ttxt], capture_output=True, text=True)
                if r.returncode == 0 and os.path.isfile(ttxt):
                    with open(ttxt, "rb") as tf:
                        return tf.read(524288).decode("cp1251", errors="replace")
            finally:
                try: os.unlink(ttxt)
                except OSError: pass

    with open(path, "rb") as f:
        raw = f.read(524288)
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        return raw.decode("cp1251", errors="replace")


def render_text_pdf(in_path: str, out_pdf: str):
    if not os.path.isfile(in_path):
        sys.exit(1)
    text = read_text_auto(in_path)
    f_hdr = load_font(26, bold=True)
    f_txt = load_font(26, bold=False)

    wrapped = []
    for raw_ln in text.replace("\r\n", "\n").replace("\r", "\n").split("\n"):
        if not raw_ln:
            wrapped.append("")
        else:
            wrapped.extend(textwrap.wrap(raw_ln, width=78, replace_whitespace=False, drop_whitespace=False))
    if not wrapped:
        wrapped = ["(Пустой документ)"]

    line_h = 36
    lines_per_page = max(10, (PAGE_H - MARGIN_Y * 2 - 70) // line_h)
    pages = []
    base = os.path.basename(in_path)
    for pi in range(0, len(wrapped), lines_per_page):
        if len(pages) >= MAX_PAGES:
            break
        chunk = wrapped[pi : pi + lines_per_page]
        im = Image.new("RGB", (PAGE_W, PAGE_H), (255, 255, 255))
        dr = ImageDraw.Draw(im)
        pno = len(pages) + 1
        dr.text((MARGIN_X, 60), f"{base}   (стр. {pno})", fill=(80, 80, 80), font=f_hdr)
        dr.line([(MARGIN_X, 102), (PAGE_W - MARGIN_X, 102)], fill=(140, 140, 140), width=2)
        y = MARGIN_Y + 12
        for ln in chunk:
            if ln:
                dr.text((MARGIN_X, y), ln, fill=(0, 0, 0), font=f_txt)
            y += line_h
        pages.append(im)

    pages[0].save(out_pdf, "PDF", resolution=200.0, save_all=True, append_images=pages[1:])
    print("OK")


def main():
    if len(sys.argv) < 3:
        sys.exit(1)
    cmd = sys.argv[1]
    try:
        if cmd == "test-page":
            render_test_page(sys.argv[2])
        elif cmd == "text" and len(sys.argv) >= 4:
            render_text_pdf(sys.argv[2], sys.argv[3])
        else:
            sys.exit(1)
    except Exception:
        sys.exit(1)


if __name__ == "__main__":
    main()
