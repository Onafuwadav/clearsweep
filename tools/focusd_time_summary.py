#!/usr/bin/env python3
# focusd-sweep CSVs -> per method: statuses, time per tile median/p95/max, median frames.
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
# noqa: E402  (the same checker as make check-results)
import check_results
# noqa: E402  (the same nearest-rank rule)
from bench_summary import percentile

DESCRIPTION = "Print focusd's time per tile for each method, from a stamped focusd-sweep CSV."

FORMAT = "focusd-sweep"
METHODS = ["clearsweep", "flowb", "flowb_ramps", "stopgo"]
STATUSES = ["ok", "edge", "low_signal", "camera_fault"]


# The data rows of one checked CSV, as dicts keyed by column name.
def rows_of(text):
    lines = [ln for ln in text.split("\n") if ln and not ln.startswith("#")]
    cols = lines[0].split(",")
    return [dict(zip(cols, ln.split(","))) for ln in lines[1:]]


# rows -> {method: statistics}; time per tile is t_reply_ns - t_request_ns, every status counted,
# XY move excluded (the client makes it first). Nearest-rank percentiles, as bench_summary.
def summarise(rows):
    out = {}
    for m in METHODS:
        rs = [r for r in rows if r["method"] == m]
        if not rs:
            continue
        times = sorted((int(r["t_reply_ns"]) - int(r["t_request_ns"])) / 1e9 for r in rs)
        frames = sorted(int(r["frames_captured"]) for r in rs)
        s = {"sweeps": len(rs),
             "median_s": percentile(times, 50), "p95_s": percentile(times, 95),
             "max_s": times[-1], "median_frames": percentile(frames, 50)}
        for st in STATUSES:
            s[st] = sum(1 for r in rs if r["status"] == st)
        out[m] = s
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    ap.add_argument("folder", nargs="?", default="results/focusd-time")
    args = ap.parse_args(argv)

    folder = Path(args.folder)
    if not folder.is_dir():
        print(f"focusd_time_summary: folder '{folder}' does not exist", file=sys.stderr)
        return 2
    formats = check_results.load_formats()
    files, problems = [], []
    for path in sorted(folder.glob("*.csv")):
        text = path.read_text(encoding="utf-8")
        fmt, probs = check_results.check_text(text, formats)
        if fmt != FORMAT:
            continue
        for n, msg in probs:
            problems.append(f"{path}:{n}: {msg}" if n is not None else f"{path}: {msg}")
        files.append((path, text))
    if problems:
        for p in problems:
            print(p)
        print(f"focusd_time_summary: {len(problems)} problems; no figures printed")
        return 1
    if not files:
        print(f"focusd_time_summary: no {FORMAT} CSV in {folder}")
        return 1

    for path, text in files:
        print(f"{path}")
        print(f"  {'method':<12} {'sweeps':>6} {'ok':>4} {'edge':>4} {'low':>4} {'fault':>5} "
              f"{'median s':>9} {'p95 s':>7} {'max s':>7} {'median frames':>13}")
        for m, s in summarise(rows_of(text)).items():
            print(f"  {m:<12} {s['sweeps']:>6} {s['ok']:>4} {s['edge']:>4} "
                  f"{s['low_signal']:>4} {s['camera_fault']:>5} {s['median_s']:>9.3f} "
                  f"{s['p95_s']:>7.3f} {s['max_s']:>7.3f} {s['median_frames']:>13}")
    print("time per tile = t_reply_ns - t_request_ns of every sweep (the XY move to the tile "
          "is not included); percentiles by nearest rank")
    return 0


if __name__ == "__main__":
    sys.exit(main())
