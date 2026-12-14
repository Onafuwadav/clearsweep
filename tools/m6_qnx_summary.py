#!/usr/bin/env python3
# m6-qnx-time CSVs -> per metric: frames timed and median, p95 and max ms per frame on QNX.
import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
# noqa: E402  (the same checker as make check-results)
import check_results
# noqa: E402  (the same nearest-rank rule)
from bench_summary import percentile

DESCRIPTION = "Print each focus metric's time per frame on QNX, from a stamped m6-qnx-time CSV."

FORMAT = "m6-qnx-time"
# In the order m6_time times them
METRICS = ["brenner", "tenengrad", "normvar", "laplacian"]
WHOLE = re.compile(r"^[0-9]+$")


# A file's rows break a rule the column table states; main prints it and exits 1.
class RowError(Exception):
    pass


# Checked CSV text -> {metric: [ns, ...] in frame order}.
# RowError: unknown metric, frame or ns not whole (or ns 0), a frame twice, metrics on other frames.
def times_of(text):
    lines = [ln for ln in text.split("\n") if ln and not ln.startswith("#")]
    cols = lines[0].split(",")
    by_metric = {}
    for n, ln in enumerate(lines[1:], 1):
        r = dict(zip(cols, ln.split(",")))
        m, frame, ns = r["metric"], r["frame"], r["ns"]
        if m not in METRICS:
            raise RowError(f"row {n}: unknown metric '{m}'")
        if not WHOLE.match(frame) or not WHOLE.match(ns) or int(ns) == 0:
            raise RowError(f"row {n}: frame '{frame}' or ns '{ns}' is not a whole number "
                           "(ns above 0)")
        frames = by_metric.setdefault(m, {})
        if int(frame) in frames:
            raise RowError(f"row {n}: {m} on frame {frame} twice")
        frames[int(frame)] = int(ns)
    if not by_metric:
        raise RowError("no rows")
    sets = {m: set(f) for m, f in by_metric.items()}
    first = next(iter(sets))
    for m, s in sets.items():
        if s != sets[first]:
            raise RowError(f"{m} was timed on other frames than {first}")
    return {m: [f[k] for k in sorted(f)] for m, f in
            sorted(by_metric.items(), key=lambda kv: METRICS.index(kv[0]))}


# {metric: [ns, ...]} -> {metric: {"frames", "median_ms", "p95_ms", "max_ms"}}; nearest rank.
def summarise(times):
    out = {}
    for m, ns in times.items():
        ms = sorted(v / 1e6 for v in ns)
        out[m] = {"frames": len(ms), "median_ms": percentile(ms, 50),
                  "p95_ms": percentile(ms, 95), "max_ms": ms[-1]}
    return out


# A folder -> [(file name, text)] of its m6-qnx-time CSVs and the problem lines; each file must
# pass check_results and the row checks above.
def load(folder):
    formats = check_results.load_formats()
    files, problems = [], []
    for path in sorted(Path(folder).glob("*.csv")):
        text = path.read_text(encoding="utf-8")
        fmt, probs = check_results.check_text(text, formats)
        if fmt != FORMAT:
            continue
        for n, msg in probs:
            problems.append(f"{path.name}:{n}: {msg}" if n is not None else f"{path.name}: {msg}")
        if not probs:
            try:
                times_of(text)
            except RowError as e:
                problems.append(f"{path.name}: {e}")
        files.append((path.name, text))
    return files, problems


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    ap.add_argument("folder", nargs="?", default="results/m6-qnx")
    args = ap.parse_args(argv)

    folder = Path(args.folder)
    if not folder.is_dir():
        print(f"m6_qnx_summary: folder '{folder}' does not exist", file=sys.stderr)
        return 2
    files, problems = load(folder)
    if problems:
        for p in problems:
            print(p)
        print(f"m6_qnx_summary: {len(problems)} problems; no figures printed")
        return 1
    if not files:
        print(f"m6_qnx_summary: no {FORMAT} CSV in {folder}")
        return 1

    for name, text in files:
        print(name)
        print(f"  {'metric':<10} {'frames':>6} {'median ms':>10} {'p95 ms':>8} {'max ms':>8}")
        for m, s in summarise(times_of(text)).items():
            print(f"  {m:<10} {s['frames']:>6} {s['median_ms']:>10.3f} {s['p95_ms']:>8.3f} "
                  f"{s['max_ms']:>8.3f}")
    print("ms per frame = one metric call on one frame, on the QEMU guest at focusd's priority "
          "and core; percentiles by nearest rank")
    return 0


if __name__ == "__main__":
    sys.exit(main())
