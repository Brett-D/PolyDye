"""Build hardware/PolyDye_Schematics.pdf: cover and index, system interconnect sheet, cable and pin-to-pin
tables, then the main, daughter and interface board schematics.

It also regenerates the four KiCad projects (gen_schematics.py), their single-sheet PDFs and ERC reports, and
the generated tables in hardware/SCHEMATICS.md, so everything comes from the same data (polydye_hw.py).

    python tools/build_pdf.py             (run from hardware/)
    python tools/build_pdf.py --md-only   (only refresh the SCHEMATICS.md tables; no KiCad or browser needed)

Needs kicad-cli (KiCad 8 or newer), Microsoft Edge or Google Chrome for headless HTML-to-PDF printing, and pypdf.
Set KICAD_CLI or PDF_BROWSER to point at the programs if they aren't found.
"""
import argparse
import glob
import html
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import polydye_hw as hw
from gen_schematics import generate

HW = Path(__file__).resolve().parent.parent
OUT_PDF = HW / "PolyDye_Schematics.pdf"
MD = HW / "SCHEMATICS.md"
SHEETS = [("system", "PolyDye_System", "System interconnect (KiCad sheet)"),
          ("main", "PolyDye_Main", "Main board schematic"),
          ("daughter", "PolyDye_Daughter", "Daughter board schematic"),
          ("interface", "PolyDye_Interface", "Interface board schematic")]


def find_tool(env, names, patterns):
    if os.environ.get(env):
        return os.environ[env]
    for name in names:
        path = shutil.which(name)
        if path:
            return path
    for pat in patterns:
        hits = sorted(glob.glob(os.path.expandvars(pat)), reverse=True)
        if hits:
            return hits[0]
    sys.exit(f"Can't find {names[0]}. Set {env} to its full path.")


def kicad_cli():
    return find_tool("KICAD_CLI", ["kicad-cli"], [
        r"%LOCALAPPDATA%\Programs\KiCad\*\bin\kicad-cli.exe", r"%ProgramFiles%\KiCad\*\bin\kicad-cli.exe",
        "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli"])


def browser():
    return find_tool("PDF_BROWSER", ["msedge", "google-chrome", "chromium", "chromium-browser", "chrome"], [
        r"%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe",
        r"%ProgramFiles%\Microsoft\Edge\Application\msedge.exe",
        r"%ProgramFiles%\Google\Chrome\Application\chrome.exe",
        "/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge",
        "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"])


# --- table rendering -----------------------------------------------------------------------------------------
def tick(cell):
    return re.sub(r"\bOK\b", "\u2705", str(cell))


def md_table(cols, rows):
    def esc(c):
        return tick(c).replace("|", "\\|").replace("<", "&lt;").replace(">", "&gt;")
    out = ["| " + " | ".join(cols) + " |", "|" + "---|" * len(cols)]
    out += ["| " + " | ".join(esc(c) for c in r) + " |" for r in rows]
    return "\n".join(out)


def html_table(cols, rows):
    head = "".join(f"<th>{html.escape(c)}</th>" for c in cols)
    body = []
    for r in rows:
        cells = []
        for c in r:
            txt = html.escape(tick(c))
            cls = ' class="tbd"' if re.search(r"\bTBD\b", str(c)) or str(c).strip() == "?" else ""
            cells.append(f"<td{cls}>{txt}</td>")
        body.append("<tr>" + "".join(cells) + "</tr>")
    return f"<table><thead><tr>{head}</tr></thead><tbody>{''.join(body)}</tbody></table>"


def update_markdown():
    text = MD.read_text(encoding="utf-8")
    for key, _title, cols, rows, notes in hw.all_tables() + [("legend", "", ["Tag", "Meaning"], hw.LEGEND, [])]:
        begin, end = f"<!-- BEGIN GENERATED: {key} -->", f"<!-- END GENERATED: {key} -->"
        if begin not in text or end not in text:
            sys.exit(f"{MD.name}: missing markers for '{key}'")
        block = md_table(cols, rows) + "".join(f"\n\n{tick(n)}" for n in notes)
        pre, rest = text.split(begin, 1)
        _old, post = rest.split(end, 1)
        text = f"{pre}{begin}\n{block}\n{end}{post}"
    MD.write_text(text, encoding="utf-8", newline="\n")
    print(f"updated {MD.relative_to(HW.parent)}")


# --- HTML pages ----------------------------------------------------------------------------------------------
CSS = """
@page { size: A3 landscape; margin: 12mm 14mm; }
body { font-family: 'Segoe UI', Arial, sans-serif; font-size: 9.5pt; color: #111; }
h1 { font-size: 24pt; margin: 0 0 4pt; }
h2 { font-size: 14pt; margin: 14pt 0 5pt; border-bottom: 2px solid #333; break-after: avoid; }
p, li { line-height: 1.35; }
table { border-collapse: collapse; width: 100%; margin-bottom: 6pt; }
th, td { border: 1px solid #999; padding: 3pt 5pt; vertical-align: top; text-align: left; }
th { background: #e6e6e6; }
tr { break-inside: avoid; }
tr:nth-child(even) td { background: #f7f7f7; }
td.tbd { background: #fff4d6 !important; }
.note { margin: 3pt 0; }
.safety { border: 2px solid #c20000; color: #c20000; padding: 6pt 10pt; font-weight: 600; margin: 8pt 0; }
.sub { color: #444; font-size: 11pt; margin-bottom: 10pt; }
.cols { display: flex; gap: 18pt; }
.cols > div { flex: 1; }
"""


def page(title, body):
    return (f"<!doctype html><html><head><meta charset='utf-8'><title>{html.escape(title)}</title>"
            f"<style>{CSS}</style></head><body>{body}</body></html>")


def tables_html():
    parts = ["<h1>Cables, power and pin-to-pin tables</h1>",
             f"<div class='sub'>Generated from hardware/tools/polydye_hw.py ({hw.REV}, {hw.DATE}). "
             "Yellow cells are not known yet; see the open items at the end.</div>"]
    for i, (key, title, cols, rows, notes) in enumerate(hw.all_tables(), 1):
        parts.append(f"<h2 id='{key}'>{i}. {html.escape(title)}</h2>")
        parts.append(html_table(cols, rows))
        parts += [f"<p class='note'>{html.escape(tick(n))}</p>" for n in notes]
    return page("Tables", "".join(parts))


def block_svg():
    """Small wiring overview for the cover."""
    boxes = {"psu": (10, 10, 150, 40, "5.1 V USB-C supply"), "pi": (10, 80, 150, 50, "Raspberry Pi 3 (Klipper)"),
             "prn": (10, 170, 150, 40, "Ender 3 V2 mainboard"), "ft": (10, 240, 150, 40, "FT232RL (optional)"),
             "main": (250, 60, 170, 170, "Main board (ESP32-S3)"), "dau": (520, 60, 170, 170, "Daughter board"),
             "if": (790, 60, 150, 170, "Interface board"), "cart": (1030, 60, 130, 170, "HP 63 cartridge")}
    s = ['<svg xmlns="http://www.w3.org/2000/svg" width="100%" viewBox="0 0 1170 290" '
         'font-family="Segoe UI, Arial" font-size="13">']
    for x, y, w, h, label in boxes.values():
        s.append(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="6" fill="#eef3fb" stroke="#335"/>'
                 f'<text x="{x + w / 2}" y="{y + 18}" text-anchor="middle" font-weight="600">{html.escape(label)}'
                 f'</text>')
    lines = [((160, 30), (250, 90), (168, 24), "W1 USB-C power -> J4"),
             ((160, 105), (250, 130), (168, 99), "W2 USB -> J7"),
             ((85, 130), (85, 170), (93, 154), "W3 USB"),
             ((160, 260), (250, 200), (200, 262), "W4 UART -> J1"),
             ((420, 120), (520, 120), (470, 113), "W5 J5 ribbon (14)"),
             ((420, 180), (520, 180), (470, 173), "W6 J6 power (3)"),
             ((690, 145), (790, 145), (740, 138), "W7 FFC (16)"),
             ((940, 145), (1030, 145), (985, 138), "W8 pogo (16)")]
    for (x1, y1), (x2, y2), (tx, ty), label in lines:
        s.append(f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="#c40" stroke-width="3"/>')
        anchor = "middle" if y1 == y2 else "start"
        s.append(f'<text x="{tx}" y="{ty}" text-anchor="{anchor}" font-size="11" fill="#a30">'
                 f'{html.escape(label)}</text>')
    s.append("</svg>")
    return "".join(s)


def cover_html(index):
    rows = "".join(f"<tr><td>{html.escape(t)}</td><td>{p}</td></tr>" for t, p in index)
    legend = html_table(["Tag", "Meaning"], hw.LEGEND)
    body = f"""
<h1>PolyDye hardware: schematics and interconnects</h1>
<div class="sub">Reverse-engineered draft ({hw.REV}, {hw.DATE}) &middot; Brett-D/polydye-firmware &middot; NCL-1.0</div>
<p>PolyDye is a full-colour inkjet add-on for 3D printers. An ESP32-S3 main board drives an HP 63 / 302 / 123 / 803
cartridge through a CD4504 level-shifter daughter board and a pogo-pin interface board. This document shows every
board and how they are wired in Brett's setup: Ender 3 V2 with a Sprite extruder, Klipper on a Raspberry Pi 3.
Facts come from bench measurements, board photos, the stock firmware's GPIO use and Sprite_tm's reference design;
each one is tagged with its basis, and anything not measured is marked.</p>
{block_svg()}
<div class="cols">
<div><h2>Contents</h2><table><thead><tr><th>Section</th><th>Page</th></tr></thead><tbody>{rows}</tbody></table></div>
<div><h2>Basis tags</h2>{legend}</div>
</div>
<div class="safety">Safety: F3 (IO48) and F5 (IO17) fire the nozzle heaters through the daughter board's pulse
limiters. They must stay LOW from reset. Bench work and probing with the cartridge removed.</div>
<p class="note">Regenerate: <code>python tools/build_pdf.py</code> in <code>hardware/</code>. The schematics are written by
<code>tools/gen_schematics.py</code>; the tables come from <code>tools/polydye_hw.py</code>. The write-up is
<code>hardware/SCHEMATICS.md</code>.</p>
"""
    return page("Cover", body)


def print_pdf(exe, html_text, out, tmp):
    src = Path(tmp) / (out.stem + ".html")
    src.write_text(html_text, encoding="utf-8")
    cmd = [exe, "--headless", "--disable-gpu", "--no-first-run", "--no-default-browser-check",
           f"--user-data-dir={Path(tmp) / ('profile-' + out.stem)}", "--no-pdf-header-footer",
           f"--print-to-pdf={out}", src.as_uri()]
    subprocess.run(cmd, check=True, timeout=180, capture_output=True)
    if not out.exists():
        sys.exit(f"browser did not write {out}")


# --- main ----------------------------------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--md-only", action="store_true", help="only refresh the tables in SCHEMATICS.md")
    args = ap.parse_args()
    update_markdown()
    if args.md_only:
        return

    from pypdf import PdfReader, PdfWriter

    generate(str(HW))
    kc = kicad_cli()
    for sub, name, _title in SHEETS:
        sch = HW / sub / f"{name}.kicad_sch"
        subprocess.run([kc, "sch", "export", "pdf", "-o", str(HW / sub / f"{name}.pdf"), str(sch)], check=True,
                       capture_output=True)
        rpt = HW / sub / f"{name}_erc.rpt"
        subprocess.run([kc, "sch", "erc", "-o", str(rpt), str(sch)], check=True, capture_output=True)
        summary = [ln.strip() for ln in rpt.read_text(encoding="utf-8").splitlines() if "ERC messages" in ln]
        print(f"{name}: {summary[0] if summary else 'no ERC summary'}")

    exe = browser()
    with tempfile.TemporaryDirectory() as tmp:
        tables_pdf = Path(tmp) / "tables.pdf"
        print_pdf(exe, tables_html(), tables_pdf, tmp)
        tables = PdfReader(str(tables_pdf))

        # Find the page each table section starts on, for the index and the bookmarks.
        texts = [p.extract_text() or "" for p in tables.pages]
        sections = []
        for i, (_key, title, *_rest) in enumerate(hw.all_tables(), 1):
            head = f"{i}. {title}"
            hit = next((n for n, t in enumerate(texts) if head in " ".join(t.split())), 0)
            sections.append((head, hit))

        first_tables = 3  # cover = 1, system sheet = 2
        board_start = first_tables + len(tables.pages)
        index = [("System interconnect (KiCad sheet)", 2)]
        index += [(h, first_tables + n) for h, n in sections]
        index += [(t, board_start + i) for i, (_s, _n, t) in enumerate(SHEETS[1:])]

        cover_pdf = Path(tmp) / "cover.pdf"
        print_pdf(exe, cover_html(index), cover_pdf, tmp)
        cover = PdfReader(str(cover_pdf))
        if len(cover.pages) != 1:
            sys.exit(f"cover has {len(cover.pages)} pages; it must fit on one")

        w = PdfWriter()
        w.append(cover, import_outline=False)
        w.add_outline_item(title="Cover and contents", page_number=0)
        sysdoc = PdfReader(str(HW / "system" / "PolyDye_System.pdf"))
        w.append(sysdoc, import_outline=False)
        w.add_outline_item(title="System interconnect", page_number=1)
        w.append(tables, import_outline=False)
        parent = w.add_outline_item(title="Tables", page_number=first_tables - 1)
        for head, n in sections:
            w.add_outline_item(title=head, page_number=first_tables - 1 + n, parent=parent)
        for i, (sub, name, title) in enumerate(SHEETS[1:]):
            w.append(PdfReader(str(HW / sub / f"{name}.pdf")), import_outline=False)
            w.add_outline_item(title=title, page_number=board_start - 1 + i)
        w.add_metadata({"/Title": "PolyDye hardware: schematics and interconnects",
                        "/Author": "Brett-D/polydye-firmware", "/Subject": f"Reverse-engineered draft, {hw.REV}"})
        w.page_mode = "/UseOutlines"
        with open(OUT_PDF, "wb") as f:
            w.write(f)
    print(f"wrote {OUT_PDF.relative_to(HW.parent)}: {board_start + len(SHEETS) - 2} pages")


if __name__ == "__main__":
    main()
