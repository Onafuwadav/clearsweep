#!/usr/bin/env python3
# bench-request CSVs in a folder -> per run: outcomes, wait median/p95/p99/max, server priorities.
import argparse
import math
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
# noqa: E402  (the same checker as make check-results)
import check_results

DESCRIPTION = "Print the priority micro-benchmark's statistics from its stamped CSVs."

FORMAT = "bench-request"


# Nearest-rank p-th percentile (0 < p <= 100) of an ascending, non-empty list: rank ceil(p/100 n).
def percentile(sorted_values, p):
    rank = max(1, math.ceil(p / 100.0 * len(sorted_values)))
    return sorted_values[rank - 1]


# Checked CSV text -> statistics; wait = t_reply_ns - t_send_ns of answered requests only,
# as a timed-out request's wait is just the deadline.
def summarise(text):
    config_file = ""
    inheritance = ""
    rows = []
    for line in text.split("\n"):
        if line.startswith("# config_file: "):
            config_file = line[len("# config_file: "):]
        elif line.startswith("# config: "):
            m = check_results.CONFIG_LINE.match(line[len("# config: "):].split("#")[0].strip())
            if m and m.group(1) == "bench" and m.group(2) == "inheritance":
                inheritance = m.group(3).strip()
        elif line and not line.startswith("#") and not line.startswith("seq,"):
            rows.append(line.split(","))
    waits = sorted((int(r[2]) - int(r[1])) / 1e6 for r in rows if r[3] == "ok")
    s = {
        "config_file": config_file,
        "inheritance": inheritance,
        "requests": len(rows),
        "ok": sum(1 for r in rows if r[3] == "ok"),
        "timeout": sum(1 for r in rows if r[3] == "timeout"),
        "error": sum(1 for r in rows if r[3] == "error"),
    }
    for name, p in (("median", 50), ("p95", 95), ("p99", 99)):
        s[name] = percentile(waits, p) if waits else None
    s["max"] = waits[-1] if waits else None
    prios = {}
    for r in rows:
        if r[3] == "ok":
            prios[r[5]] = prios.get(r[5], 0) + 1
    # {priority text: answered requests}
    s["server_prio"] = prios
    return s


def fmt_ms(v):
    return "-" if v is None else f"{v:.3f}"


# {"50": 1000} -> "50:1000"; several are sorted by priority; none -> "-".
def fmt_prios(prios):
    if not prios:
        return "-"
    def key(p):
        return (0, int(p)) if p.lstrip("-").isdigit() else (1, p)
    return " ".join(f"{p or '(empty)'}:{n}" for p, n in sorted(prios.items(), key=lambda x: key(x[0])))


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    ap.add_argument("folder", nargs="?", default="results/bench")
    args = ap.parse_args(argv)

    folder = Path(args.folder)
    if not folder.is_dir():
        print(f"bench_summary: folder '{folder}' does not exist", file=sys.stderr)
        return 2
    formats = check_results.load_formats()
    files = []
    problems = []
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
        print(f"bench_summary: {len(problems)} problems; no statistics printed")
        return 1
    if not files:
        print(f"bench_summary: no {FORMAT} CSV in {folder}")
        return 1

    head = (f"{'file':<34} {'inheritance':>11} {'requests':>8} {'ok':>6} {'timeouts':>8} "
            f"{'errors':>6} {'median ms':>10} {'p95 ms':>9} {'p99 ms':>9} {'max ms':>9}  "
            f"server prio:requests")
    print(head)
    for path, text in files:
        s = summarise(text)
        print(f"{path.name:<34} {s['inheritance']:>11} {s['requests']:>8} {s['ok']:>6} "
              f"{s['timeout']:>8} {s['error']:>6} {fmt_ms(s['median']):>10} "
              f"{fmt_ms(s['p95']):>9} {fmt_ms(s['p99']):>9} {fmt_ms(s['max']):>9}  "
              f"{fmt_prios(s['server_prio'])}")
    print("wait = t_reply_ns - t_send_ns of answered (ok) requests; percentiles by nearest rank")
    return 0


if __name__ == "__main__":
    sys.exit(main())
