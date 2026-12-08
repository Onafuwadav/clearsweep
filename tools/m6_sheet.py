#!/usr/bin/env python3
# Frames -> blind HTML sheets of every plane of the test stacks, for the by-eye picks.
import argparse
import html
import shutil
import sys
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
# noqa: E402
import m6_offline as m6

DESCRIPTION = 'Sheets for the by-eye picks, measurement 6. Host only.'

# thumbnails are a quarter of the frame's width and height
THUMB_DIV = 4


def safe(sid):
    return sid.replace("/", "_")


# One sheet's HTML: each plane's thumbnail, labelled only with plane number and z (blind).
def sheet_html(sid, rows, um_per_step):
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


# frames, out, stack choice -> <out>/sheets/<stack>.html for m6_offline's test stacks, stacks.txt
# and an empty picks-template.csv. No sharpness number is computed, so the picks stay blind.
def write_sheets(frames, out, choice=m6.DEFAULT_CHOICE):
    um_per_step, stacks = m6.read_index(frames, choice.blood)
    chosen = m6.choose_stacks(stacks, choice)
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
    options = "" if choice.is_default() else f"# stack_options: {choice.options()}\n"
    (out / "stacks.txt").write_text(
        f"# measurement 6 test stacks: {choice.describe()} (tools/m6_offline.py, choose_stacks)\n"
        + options + "\n".join(chosen) + "\n")
    (out / "picks-template.csv").write_text(
        ",".join(m6.PICKS_COLUMNS) + "\n" + "".join(f"{s},,\n" for s in chosen))
    return chosen


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    ap.add_argument("--frames", required=True)
    ap.add_argument("--out", default=str(m6.DEFAULT_OUT))
    m6.add_stack_options(ap)
    a = ap.parse_args(argv)
    try:
        chosen = write_sheets(a.frames, a.out, m6.stack_choice(a))
    except m6.M6Error as e:
        print(f"m6_sheet: {e}", file=sys.stderr)
        return 1
    print(f"m6_sheet: {len(chosen)} sheets in {Path(a.out) / 'sheets'}; template "
          f"{Path(a.out) / 'picks-template.csv'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
