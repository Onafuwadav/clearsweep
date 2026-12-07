#!/usr/bin/env python3
"""tools/scan_test_check.py <scan-test folder>: check task 13's scan test (make scan-test).

The folder holds one subfolder per scan, as tools/scan_test.sh copies them from the guest:
  crash/, hang_before/, hang_holding/   a 20-tile blood scan with that fault armed at scan
                                        position 10 (csctl fault, from the scan's config);
  resume/                               a 20-tile blood scan, no fault, with scand killed
                                        mid-scan (SIGKILL) and started again.
Each has log/ (every process's CSVs), the programs' output, and for resume/ the progress
file's next_pos at the kill (killed-next-pos.txt) and the output of one more scand run on the
finished scan (scand-again.out).

Checks (agents/tasks/13-scand-superd.md, "Done when"):
  every scan: 0 lost tiles (each scan position 1 to scand.tiles has a done or flagged row in
    scand-tile.csv; docs/results-format.md, measurement 5, "tiles lost");
  each fault scan: exactly 1 fault repeat (one scand-tile row with reason fault_repeat), at the
    configured scan position; camd's fault_start row for that fault, once; superd restarted
    camd once (restarts_total 1); and the fault log holds, in order, the fault time (camd's
    fault_start), the camera-back time (superd's camd_ok, the new camd's first answered ping)
    and the resume time (scand's scan_resumed);
  resume: no fault repeat; the first call after the restart (reason resume) is at the scan
    position the progress file named when scand was killed, and that is the first position
    with no done or flagged row before it; scand run once more says the scan is complete.

Prints, for each fault, the three times as milliseconds after the fault. These are a check's
output, not a measurement: nothing here is written under results/.
Exit code 0 if every check passed; 1 otherwise, after printing how many failed.
"""
import csv
import glob
import os
import sys

FAULTS = ("crash", "hang_before", "hang_holding")
KILL_AT_LEAST = 6   # tools/qnx/scan-test-one.sh kills scand once next_pos is 6 or more


def read_rows(path):
    """The data rows of a stamped CSV, as dicts; the config lines as a dict."""
    config = {}
    lines = []
    with open(path, newline="") as f:
        for line in f:
            if line.startswith("# config:"):
                body = line[len("# config:"):].split("#", 1)[0].strip()
                if "=" in body:
                    k, v = body.split("=", 1)
                    config[k.strip()] = v.strip()
            elif not line.startswith("#") and line.strip():
                lines.append(line)
    return list(csv.DictReader(lines)), config


class Checker:
    def __init__(self):
        self.failed = 0
        self.passed = 0

    def check(self, ok, msg):
        print(("  ok    " if ok else "  FAIL  ") + msg)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok


def finished_positions(rows):
    return {int(r["scan_pos"]) for r in rows if r["tile_result"] in ("done", "flagged")}


def check_lost(c, rows, tiles):
    lost = [p for p in range(1, tiles + 1) if p not in finished_positions(rows)]
    c.check(not lost, f"0 lost tiles of {tiles} (lost: {lost if lost else 'none'})")


def fault_events(log):
    events = []
    for path in sorted(glob.glob(os.path.join(log, "fault-log-*.csv"))):
        rows, _ = read_rows(path)
        events.extend(rows)
    events.sort(key=lambda r: int(r["t_ns"]))
    return events


def check_fault_scan(c, folder, fault):
    log = os.path.join(folder, "log")
    rows, config = read_rows(os.path.join(log, "scand-tile.csv"))
    tiles = int(config.get("scand.tiles", "0"))
    pos = int(config.get("csctl.fault_scan_pos", "0"))
    c.check(config.get("csctl.fault") == fault and tiles > 0 and pos > 0,
            f"config: csctl.fault {config.get('csctl.fault')}, scand.tiles {tiles}, "
            f"csctl.fault_scan_pos {pos}")
    check_lost(c, rows, tiles)
    repeats = [int(r["scan_pos"]) for r in rows if r["reason"] == "fault_repeat"]
    c.check(repeats == [pos], f"exactly 1 fault repeat, at position {pos} (found at: {repeats})")

    ev = fault_events(log)
    starts = [e for e in ev if e["process"] == "camd" and e["event"] == "fault_start"]
    c.check(len(starts) == 1 and starts[0]["detail"] == fault,
            f"camd's fault_start row: {[e['detail'] for e in starts]}")
    totals = [e["value"] for e in ev if e["event"] == "restarts_total"]
    c.check(totals == ["1"], f"superd's restarts_total: {totals}")
    if not starts:
        return
    t0 = int(starts[0]["t_ns"])

    def first_after(process, event):
        for e in ev:
            if e["process"] == process and e["event"] == event and int(e["t_ns"]) > t0:
                return int(e["t_ns"])
        return None

    t_back = first_after("superd", "camd_ok")
    t_resume = first_after("scand", "scan_resumed")
    ok = t_back is not None and t_resume is not None and t0 < t_back <= t_resume
    c.check(ok, "fault log in order: fault_start < camd_ok (camera back) <= scan_resumed")
    if ok:
        print(f"        {fault}: fault at t {t0} ns; camera back {(t_back - t0) / 1e6:.1f} ms "
              f"later; scan resumed {(t_resume - t0) / 1e6:.1f} ms after the fault")
    print("        merged fault log from the fault on:")
    for e in ev:
        if int(e["t_ns"]) >= t0 and e["event"] not in ("pings_total", "ping_wait_max",
                                                       "restarts_total"):
            extra = " ".join(x for x in (e["scan_pos"], e["detail"], e["value"]) if x)
            print(f"          {(int(e['t_ns']) - t0) / 1e6:10.1f} ms  {e['process']:6} "
                  f"{e['event']} {extra}")


def check_resume_scan(c, folder):
    rows, config = read_rows(os.path.join(folder, "log", "scand-tile.csv"))
    tiles = int(config.get("scand.tiles", "0"))
    check_lost(c, rows, tiles)
    repeats = [r for r in rows if r["reason"] == "fault_repeat"]
    c.check(not repeats, f"no fault repeat ({len(repeats)} found)")
    with open(os.path.join(folder, "killed-next-pos.txt")) as f:
        killed = int(f.read().strip() or "0")
    resumes = [i for i, r in enumerate(rows) if r["reason"] == "resume"]
    if not c.check(len(resumes) == 1, f"one call with reason resume ({len(resumes)} found)"):
        return
    i = resumes[0]
    before = finished_positions(rows[:i])
    first_unfinished = next(p for p in range(1, tiles + 2) if p not in before)
    at = int(rows[i]["scan_pos"])
    c.check(killed >= KILL_AT_LEAST and at == killed == first_unfinished,
            f"scand killed with next_pos {killed}; started again, its first call is at "
            f"position {at}; the first position with no done or flagged row was "
            f"{first_unfinished}")
    with open(os.path.join(folder, "scand-again.out")) as f:
        again = f.read()
    c.check("already complete" in again, f"scand on the finished scan: {again.strip()[:90]}")


def main(argv):
    if len(argv) != 2 or not os.path.isdir(argv[1]):
        print("usage: tools/scan_test_check.py <scan-test folder>", file=sys.stderr)
        return 1
    top = argv[1]
    c = Checker()
    for fault in FAULTS:
        print(f"== {fault}")
        try:
            check_fault_scan(c, os.path.join(top, fault), fault)
        except (OSError, KeyError, ValueError, StopIteration) as e:
            c.check(False, f"cannot read the {fault} scan: {e}")
    print("== resume")
    try:
        check_resume_scan(c, os.path.join(top, "resume"))
    except (OSError, KeyError, ValueError, StopIteration) as e:
        c.check(False, f"cannot read the resume scan: {e}")
    print(f"scan_test_check: {c.passed} passed, {c.failed} failed")
    return 0 if c.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
