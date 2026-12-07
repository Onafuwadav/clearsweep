#!/usr/bin/env python3
"""tools/scan_test_check.py <scan-test folder> --frames <frames folder>: check the scan test
(tasks 13 and 24; make scan-test).

The folder holds one subfolder per scan, as tools/scan_test.sh copies them from the guest:
  crash/, hang_before/, hang_holding/   a 20-tile blood scan with that fault armed at scan
                                        position 10 (csctl fault, from the scan's config);
  resume/                               a 20-tile blood scan, no fault, with scand killed
                                        mid-scan (SIGKILL) and started again.
  drift_meas_on/, drift_meas_off/       a 20-tile blood scan, no fault, at the measurement
                                        drift (staged.drift_um_s not set: staged's default
                                        0.001), one seed for both, scand.drift_tracking on and
                                        off (task 24);
  drift_stress_on/, drift_stress_off/   the same at staged.drift_um_s 0.01: a labelled stress
                                        test.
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
  drift scans (agents/tasks/24-drift-tolerance.md; docs/notes/decisions.md, "Drift tracking
    (m24)", "Drift tracking subtracts the scan's baseline", "The measurement drift is staged's
    default", "Out-of-stack tolerance (m24)"):
    - each pair: staged.drift_um_s absent (measurement pair) or 0.01 (stress pair), the same
      seed in both, csctl.fault none, tracking on / off; 0 lost tiles and no fault repeat;
    - every scand-tile row's centre_offset_um is the offset rule replayed on the rows before it
      (the rule of lib/scan's scan_next_offset(), written again below: the last OK tile's
      peak - stack middle, minus the baseline set by the first OK tile since a reset), with the
      stack middles and half-ranges from the frames' index.txt; with tracking off, every offset
      is 0; the offset_reset rows in scand's fault log are exactly where the replay resets;
    - stress pair only (the measurement drift is too small to show either):
      - the later sweep centres move with the drift: over the last LAST_N tiles of the
        tracking-on scan, the mean offset cancels at least half of the drift since the baseline
        tile (|mean offset + d| < |d| / 2, d = the mean drift there minus the drift at the
        first OK tile). The drift at a tile is staged-move's true_z_end_um - z_target_um of the
        sweep's final approach (an upward move, after which true z is commanded z plus the
        drift). |d| under 0.25 um fails, as too small to show anything;
      - fewer scored frames out of stack (tools/analyse.py's rule: true z more than half a plane
        spacing beyond the first or last plane) with tracking on than off.
    Printed for all four, and as a table at the end: the numbers of out-of-stack frames and of
    sweeps with one, and the sweep centres (stack middle + offset) of the first and last tiles.
    For the measurement pair a line says whether tracking on gave more sweeps with an
    out-of-stack frame than off (decisions.md, "Tracking stays on unless ..."): reported, not a
    check.

Prints, for each fault, the three times as milliseconds after the fault. These are a check's
output, not a measurement: nothing here is written under results/.
Exit code 0 if every check passed; 1 otherwise, after printing how many failed.
"""
import argparse
import csv
import glob
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyse  # noqa: E402  (tools/ is not a package; for the frames index and out-of-stack rule)

FAULTS = ("crash", "hang_before", "hang_holding")
KILL_AT_LEAST = 6   # tools/qnx/scan-test-one.sh kills scand once next_pos is 6 or more
# The drift pairs: (label, staged.drift_um_s in the config (None: not set, staged's default),
# tracking-on folder, tracking-off folder).
DRIFT_PAIRS = (("measurement drift 0.001 um/s", None, "drift_meas_on", "drift_meas_off"),
               ("stress drift 0.01 um/s", "0.01", "drift_stress_on", "drift_stress_off"))
LAST_N = 5              # tiles at the end of the scan whose centres are compared with the drift
MIN_DRIFT_UM = 0.25     # smaller drift there cannot show tracking (half a blood plane)
OFFSET_TOL_UM = 2e-6    # scand writes offsets and peaks with 6 decimals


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


# ---- drift scans (task 24) -------------------------------------------------------------------

class Track:
    """lib/scan's scan_next_offset() and struct scan_track, written again for the replay."""

    def __init__(self):
        self.have_base, self.base, self.offset = False, 0.0, 0.0

    def next(self, last_status, last_peak=0.0, last_mid=0.0, half=0.0):
        """Update for the next call; returns True if the size cap reset it (offset_reset).
        last_status: 'none' (start or resume), 'same' (fault repeat or EDGE retry), or the
        previous tile's last scand-tile status ('ok', 'edge', 'low_signal', 'camera_fault',
        'call_failed')."""
        if last_status == "same":
            return False
        if last_status == "ok" and last_peak == last_peak:     # not NaN
            e = last_peak - last_mid
            if not self.have_base:
                self.have_base, self.base, self.offset = True, e, 0.0
                return False
            v = e - self.base
            if abs(v) > half:
                self.have_base, self.offset = False, 0.0
                return True
            self.offset = v
            return False
        self.have_base, self.offset = False, 0.0
        return False


def mid_half(refs, tile):
    lo, hi = refs.planes[tile][0]["z_um"], refs.planes[tile][-1]["z_um"]
    return (lo + hi) / 2, (hi - lo) / 2


def replay_offsets(rows, refs, tracking):
    """The offset each scand-tile row should carry, and the positions where the size cap resets
    it, by the rule, from the rows in order."""
    want, resets = [], set()
    tr, prev_row = Track(), None
    for r in rows:
        mid, half = mid_half(refs, int(r["tile"]))
        if not tracking or prev_row is None or r["reason"] == "resume":
            tr.next("none")
        elif r["reason"] in ("fault_repeat", "edge_retry"):
            tr.next("same")
        else:
            pmid, _ = mid_half(refs, int(prev_row["tile"]))
            peak = float(prev_row["peak_z_um"]) if prev_row["peak_z_um"] else float("nan")
            if tr.next(prev_row["status"], peak, pmid, half):
                resets.add(int(r["scan_pos"]))
        want.append(tr.offset)
        prev_row = r
    return want, resets


def read_all(log, pattern):
    rows = []
    for path in sorted(glob.glob(os.path.join(log, pattern))):
        rows.extend(read_rows(path)[0])
    return rows


def drift_scan(c, folder, refs, tracking, drift_um_s):
    """Checks one drift scan; returns its numbers for the comparison."""
    log = os.path.join(folder, "log")
    rows, config = read_rows(os.path.join(log, "scand-tile.csv"))
    tiles = int(config.get("scand.tiles", "0"))
    want_track = "on" if tracking else "off"
    c.check(config.get("staged.drift_um_s") == drift_um_s and
            config.get("scand.drift_tracking") == want_track and
            config.get("csctl.fault") == "none" and tiles > 0,
            f"config: staged.drift_um_s {config.get('staged.drift_um_s')}, "
            f"scand.drift_tracking {config.get('scand.drift_tracking')}, csctl.fault "
            f"{config.get('csctl.fault')}, scand.tiles {tiles}")
    check_lost(c, rows, tiles)
    repeats = [r for r in rows if r["reason"] == "fault_repeat"]
    c.check(not repeats, f"no fault repeat ({len(repeats)} found)")

    want, resets = replay_offsets(rows, refs, tracking)
    got = [float(r["centre_offset_um"]) for r in rows]
    bad = [int(r["scan_pos"]) for r, g, w in zip(rows, got, want) if abs(g - w) > OFFSET_TOL_UM]
    c.check(not bad, f"centre_offset_um of all {len(rows)} rows follows the offset rule "
                     f"(tracking {want_track}; rows that differ, by scan position: "
                     f"{bad if bad else 'none'})")
    logged = {int(e["scan_pos"]) for e in fault_events(log)
              if e["process"] == "scand" and e["event"] == "offset_reset"}
    c.check(logged == resets, f"offset_reset rows at positions {sorted(logged)}; the rule resets "
                              f"at {sorted(resets)}")

    # Per sweep: its tile, offset and centre; the drift staged measured at its final approach;
    # its scored frames' out-of-stack count.
    sweeps = {r["sweep_id"]: r for r in read_all(log, "focusd-sweep*.csv")}
    moves = {r["t0_ns"]: r for r in read_all(log, "staged-move*.csv")}
    camd = {(r["clock_t0_ns"], r["frame_no"]): r for r in read_all(log, "camd-frame*.csv")
            if r["client"] == "focusd"}
    frames = {}
    for f in read_all(log, "focusd-frame*.csv"):
        frames.setdefault(f["sweep_id"], []).append(f)
    per_tile = []
    for r, off in zip(rows, got):
        tile = int(r["tile"])
        mid = (refs.planes[tile][0]["z_um"] + refs.planes[tile][-1]["z_um"]) / 2
        s = sweeps.get(r["sweep_id"])
        drift = None
        if s is not None and s["status"] == "ok" and s["final_move_t0_ns"] in moves:
            m = moves[s["final_move_t0_ns"]]
            drift = float(m["true_z_end_um"]) - float(m["z_target_um"])
        oos = 0
        if s is not None:
            for f in frames.get(r["sweep_id"], []):
                if f["status"] != "scored":
                    continue
                cr = camd.get((s["clock_t0_ns"], f["frame_no"]))
                if cr is None:
                    raise ValueError(f"sweep {r['sweep_id']} frame {f['frame_no']} has no "
                                     "camd-frame row")
                if int(cr["tile"]) != tile:
                    raise ValueError(f"camd frame {f['frame_no']} is from tile {cr['tile']}, "
                                     f"scand-tile says tile {tile}")
                if refs.out_of_stack(tile, float(cr["true_z_um"])):
                    if cr["out_of_stack"] != "1":
                        raise ValueError(f"camd frame {f['frame_no']} is beyond the tolerance "
                                         "but not flagged by camd")
                    oos += 1
        per_tile.append({"pos": int(r["scan_pos"]), "tile": tile, "status": r["status"],
                         "offset": off,
                         "centre": mid + off, "drift": drift, "oos": oos})
    n_frames = sum(t["oos"] for t in per_tile)
    n_sweeps = sum(1 for t in per_tile if t["oos"] > 0)
    first, last = per_tile[0], per_tile[-1]

    def drift_text(t):
        return "no OK final approach" if t["drift"] is None else f"{t['drift']:+.3f} um"

    print(f"        tracking {want_track}: first tile (position {first['pos']}, tile "
          f"{first['tile']}) sweep centre {first['centre']:.3f} um (offset "
          f"{first['offset']:+.3f}), drift {drift_text(first)}; last tile (position "
          f"{last['pos']}, tile {last['tile']}) sweep centre {last['centre']:.3f} um (offset "
          f"{last['offset']:+.3f}), drift {drift_text(last)}")
    print(f"        tracking {want_track}: {n_frames} scored frames out of stack; {n_sweeps} of "
          f"{len(per_tile)} sweeps with an out-of-stack frame")
    return {"tiles": per_tile, "frames": n_frames, "sweeps": n_sweeps, "seed":
            (config.get("run.base_seed"), config.get("run.repeat"))}


def check_pair(c, top, refs, label, drift_um_s, on_name, off_name):
    """One pair of drift scans, tracking on and off. Returns {name: numbers} of those read."""
    got = {}
    for name, tracking in ((on_name, True), (off_name, False)):
        print(f"== {name} ({label})")
        try:
            got[name] = drift_scan(c, os.path.join(top, name), refs, tracking, drift_um_s)
        except (OSError, KeyError, ValueError, IndexError, StopIteration,
                analyse.AnalysisError) as e:
            c.check(False, f"cannot read the {name} scan: {e}")
    if len(got) != 2:
        return got
    on, off = got[on_name], got[off_name]
    print(f"== {label}: tracking on against off")
    c.check(on["seed"] == off["seed"], f"same seed in both scans: {on['seed']} and {off['seed']}")
    if drift_um_s is None:
        more = on["sweeps"] > off["sweeps"]
        print(f"        {label}: sweeps with an out-of-stack frame: tracking on {on['sweeps']}, "
              f"off {off['sweeps']}; tracking on gives "
              f"{'MORE' if more else 'not more'} (decisions.md: scand.drift_tracking's default "
              f"is {'off' if more else 'on'} by this)")
        return got
    # Stress pair: the drift is large enough to show tracking.
    oks = [t for t in on["tiles"] if t["status"] == "ok" and t["drift"] is not None]
    last = [t for t in on["tiles"][-LAST_N:] if t["drift"] is not None]
    if c.check(len(last) > 0 and len(oks) > 0,
               f"tracking on: an OK final approach among the last {LAST_N} tiles ({len(last)}) "
               "and a first OK tile"):
        d = sum(t["drift"] for t in last) / len(last) - oks[0]["drift"]
        o = sum(t["offset"] for t in last) / len(last)
        c.check(abs(d) >= MIN_DRIFT_UM and abs(o + d) < abs(d) / 2,
                f"later sweep centres move with the drift: over the last {len(last)} tiles, "
                f"drift since the first OK tile {d:+.3f} um, mean offset {o:+.3f} um, left "
                f"after the offset {o + d:+.3f} um (must be under half the drift, and the drift "
                f"at least {MIN_DRIFT_UM} um)")
    c.check(on["frames"] < off["frames"],
            f"fewer out-of-stack frames with tracking on ({on['frames']}; {on['sweeps']} sweeps) "
            f"than off ({off['frames']}; {off['sweeps']} sweeps)")
    return got


def check_drift(c, top, frames_dir):
    refs = analyse.References(frames_dir, "")   # the index only; no reference focus needed
    table = []
    for label, drift_um_s, on_name, off_name in DRIFT_PAIRS:
        got = check_pair(c, top, refs, label, drift_um_s, on_name, off_name)
        for name, tracking in ((on_name, "on"), (off_name, "off")):
            if name in got:
                table.append((label, tracking, got[name]))
    print("== drift scans: summary")
    print(f"        {'drift':<30} {'tracking':<8} {'oos frames':>10} {'oos sweeps':>10} "
          f"{'first centre um':>16} {'last centre um':>15}")
    for label, tracking, g in table:
        print(f"        {label:<30} {tracking:<8} {g['frames']:>10} "
              f"{g['sweeps']:>5} of {len(g['tiles']):<2} {g['tiles'][0]['centre']:>16.3f} "
              f"{g['tiles'][-1]['centre']:>15.3f}")


def main(argv):
    ap = argparse.ArgumentParser(prog="tools/scan_test_check.py")
    ap.add_argument("folder")
    ap.add_argument("--frames", required=True, help="the frames folder (its index.txt)")
    try:
        a = ap.parse_args(argv[1:])
    except SystemExit:
        return 1
    if not os.path.isdir(a.folder):
        print("usage: tools/scan_test_check.py <scan-test folder> --frames <frames folder>",
              file=sys.stderr)
        return 1
    top = a.folder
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
    check_drift(c, top, a.frames)
    print(f"scan_test_check: {c.passed} passed, {c.failed} failed")
    return 0 if c.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
