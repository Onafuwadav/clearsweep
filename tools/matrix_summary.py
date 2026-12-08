#!/usr/bin/env python3
# run_matrix batch folder -> each config's time, and dry-run estimates of each measurement's limit.
import math
import sys
from pathlib import Path

USAGE = "Usage:\n    python3 tools/matrix_summary.py <batch folder>"

M4_SWEEPS = 10
LIMIT_FACTOR = 3


def read_kv(path):
    out = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        if "=" in line and not line.lstrip().startswith("#"):
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip()
    return out


# {'process.key': value} from a CSV stamp's '# config:' lines.
def read_config(lines):
    out = {}
    for text in lines:
        body = text.split("#", 1)[0].strip()
        if "=" in body:
            k, v = body.split("=", 1)
            out[k.strip()] = v.strip()
    return out


# (sum of seconds, count, config settings) from one focusd-sweep.csv.
def sweep_times(csv):
    lines = Path(csv).read_text(encoding="utf-8").splitlines()
    config = [ln[len("# config: "):] for ln in lines if ln.startswith("# config: ")]
    body = [ln for ln in lines if not ln.startswith("#")]
    cols = body[0].split(",")
    total, n = 0.0, 0
    for row in body[1:]:
        r = dict(zip(cols, row.split(",")))
        total += (int(r["t_reply_ns"]) - int(r["t_request_ns"])) / 1e9
        n += 1
    return total, n, read_config(config)


# Dry-run estimate per config: overhead + N x (sweep time + XY move), N = the config's sweeps;
# the limit is LIMIT_FACTOR x the longest estimate per measurement, in whole minutes rounded up.
def main(argv):
    if len(argv) != 2:
        print(USAGE, file=sys.stderr)
        return 1
    batch = Path(argv[1])
    runs = sorted(p for p in (batch / "runs").glob("*") if (p / "run.txt").is_file())
    if not runs:
        print(f"matrix_summary: no finished config in {batch}/runs", file=sys.stderr)
        return 1
    print(f"{'config':44} {'m':3} {'sweeps':>6} {'elapsed_s':>9} {'sweep_s':>8} "
          f"{'est_full_s':>10}")
    longest = {}
    counts = {}
    for run in runs:
        info = read_kv(run / "run.txt")
        m = info.get("measurement", "?")
        counts[m] = counts.get(m, 0) + 1
        elapsed = float(info["elapsed_s"])
        swept, n, settings = 0.0, 0, {}
        csv = run / "log" / "focusd-sweep.csv"
        if csv.is_file():
            swept, n, settings = sweep_times(csv)
        est = ""
        # estimates only from a dry run's single sweep
        if n == 1:
            per = swept / n
            if m == "m4":
                full_n, xy = M4_SWEEPS, 0.0
            else:
                full_n = int(settings.get("scand.tiles", "100"))
                xy = float(settings.get("staged.xy_delay_ms", "1000")) / 1000
            e = (elapsed - swept) + full_n * (per + xy)
            est = f"{e:.0f}"
            longest[m] = max(longest.get(m, 0.0), e)
        print(f"{run.name:44} {m:3} {info.get('sweeps', '?'):>6} {elapsed:9.0f} {swept:8.1f} "
              f"{est:>10}")
    print()
    print("per measurement: configs finished; longest estimated full length; "
          f"{LIMIT_FACTOR} x that, in whole minutes rounded up")
    for m in sorted(counts):
        if m in longest:
            limit = math.ceil(LIMIT_FACTOR * longest[m] / 60)
            print(f"  {m}: {counts[m]} configs; longest estimate {longest[m]:.0f} s; "
                  f"time limit {limit} min")
        else:
            print(f"  {m}: {counts[m]} configs; no estimate (only configs with exactly one "
                  "sweep, a dry run's, are estimated)")
    failed = batch / "failed.txt"
    if failed.is_file() and failed.read_text(encoding="utf-8").strip():
        print()
        print("failed.txt:")
        print(failed.read_text(encoding="utf-8").rstrip())
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
