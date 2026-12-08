#!/usr/bin/env python3
"""Sheets for the by-eye picks, measurement 6 (task 19). Host only.

    python3 tools/m6_sheet.py --frames DIR [--out DIR]     (make m6-sheets FRAMES=DIR)

For each of the 20 test stacks (the same list as tools/m6_offline.py: zea/8, USAF/11 and 18 blood
tiles drawn with its fixed seed) it writes <out>/sheets/<stack>.html, with '/' in the stack name
written as '_'. The sheet shows every plane as a PNG thumbnail that links to the full-size PNG,
labelled only with its plane number and its z. No sharpness number of any kind is computed or
written, so the picks stay blind.

It also writes <out>/stacks.txt (the 20 stacks and the seed) and <out>/picks-template.csv
(stack,sharpest_plane_z_steps,notes), which the picker fills in and commits as
docs/notes/by-eye-picks.csv.
"""
import argparse
import html
import shutil
import sys
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
import m6_offline as m6  # noqa: E402

DESCRIPTION = 'Sheets for the by-eye picks, measurement 6. Host only.'

THUMB_DIV = 4          # thumbnails are a quarter of the frame's width and height


def safe(sid):
    return sid.replace("/", "_")


def sheet_html(sid, rows, um_per_step):
    """The HTML of one sheet. rows are the stack's planes in z order."""
    name = safe(sid)
    out = ["<!DOCTYPE html>", "<html><head><meta charset=\"utf-8\">",
           f"<title>{html.escape(sid)}: by-eye pick</title>",
           "<style>body{font-family:sans-serif} figure{display:inline-block;margin:6px}"
           "figcaption{text-align:center;font-size:13px}</style></head><body>",
           f"<h1>{html.escape(sid)}</h1>",
           f"<p>{len(rows)} planes, lowest z first. Click a picture for full size. Write the z "
           f"(steps) of the sharpest plane in picks-template.csv.</p>"]
    for r in rows:
        z = r["z_steps"]
        out.append(f"<figure><a href=\"{name}/plane-{r['plane']:03d}.png\">"
                   f"<img src=\"{name}/plane-{r['plane']:03d}-small.png\" "
                   f"alt=\"plane {r['plane']}\"></a>"
                   f"<figcaption>plane {r['plane']}, z {z} steps ({z * um_per_step:.2f} um)"
                   f"</figcaption></figure>")
    out.append("</body></html>")
    return "\n".join(out) + "\n"


def write_sheets(frames, out):
    um_per_step, stacks = m6.read_index(frames)
    chosen = m6.choose_stacks(stacks)
    out = Path(out)
    sheets = out / "sheets"
    if sheets.exists():
        shutil.rmtree(sheets)
    sheets.mkdir(parents=True)
    for sid in chosen:
        rows = stacks[sid]
        d = sheets / safe(sid)
        d.mkdir()
        for r in rows:
            img = Image.fromarray(m6.read_frame(frames, r), mode="L")
            img.save(d / f"plane-{r['plane']:03d}.png")
            img.resize((r["width"] // THUMB_DIV, r["height"] // THUMB_DIV), Image.BOX).save(
                d / f"plane-{r['plane']:03d}-small.png")
        (sheets / f"{safe(sid)}.html").write_text(sheet_html(sid, rows, um_per_step),
                                                  encoding="utf-8")
    (out / "stacks.txt").write_text(
        f"# measurement 6 test stacks: zea/8, USAF/11 and {m6.N_BLOOD} blood tiles drawn with "
        f"seed {m6.STACK_SEED} (tools/m6_offline.py, choose_stacks)\n" + "\n".join(chosen) + "\n")
    (out / "picks-template.csv").write_text(
        ",".join(m6.PICKS_COLUMNS) + "\n" + "".join(f"{s},,\n" for s in chosen))
    return chosen


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    ap.add_argument("--frames", required=True)
    ap.add_argument("--out", default=str(m6.DEFAULT_OUT))
    a = ap.parse_args(argv)
    try:
        chosen = write_sheets(a.frames, a.out)
    except m6.M6Error as e:
        print(f"m6_sheet: {e}", file=sys.stderr)
        return 1
    print(f"m6_sheet: {len(chosen)} sheets in {Path(a.out) / 'sheets'}; template "
          f"{Path(a.out) / 'picks-template.csv'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
