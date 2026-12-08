"""Host tests for task 14's run tooling, with no QNX guest: the config list (tools/make_configs.py),
the list of known keys (tools/config_keys.py), the time limits against camd's and inspectd's
in-memory logs, and tools/run_matrix's checks that run before any program starts (unknown keys,
the measurement line, skipping finished and failed configs, configs cut off by a guest restart,
the pid file). Made-up inputs only."""

import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
REPO = TOOLS.parent
sys.path.insert(0, str(TOOLS))
import analyse  # noqa: E402
import config_keys  # noqa: E402
import make_configs  # noqa: E402

RUN_MATRIX = TOOLS / "run_matrix"


def define(path, name):
    """The value of '#define <name> <whole number>' in a C file."""
    m = re.search(rf"^#define\s+{name}\s+(\d+)\b", Path(path).read_text(), re.M)
    assert m, f"no #define {name} in {path}"
    return int(m.group(1))


def limits():
    """{'m2': minutes, ...} from tools/run_matrix's LIMIT_MIN_mN lines."""
    text = RUN_MATRIX.read_text()
    return {m: int(v) for m, v in re.findall(r"^LIMIT_MIN_(m[2-5])=(\d+)\s*$", text, re.M)}


class TimeLimitTests(unittest.TestCase):
    def test_every_measurement_has_a_limit(self):
        self.assertEqual(sorted(limits()), ["m2", "m3", "m4", "m5"])

    def test_camd_log_covers_the_longest_limit(self):
        # decisions.md (m11 review): camd's in-memory log is sized from run_matrix's longest
        # per-config time limit. They must agree exactly.
        longest = max(limits().values())
        self.assertEqual(define(REPO / "src/camd/camd.c", "LOG_MAX_MINUTES"), longest)

    def test_inspectd_log_covers_the_longest_limit(self):
        longest = max(limits().values())
        self.assertEqual(define(REPO / "src/inspectd/inspectd.c", "INSPECTD_LOG_MAX_MINUTES"),
                         longest)

    def test_m4_sweeps_are_the_plans_ten(self):
        self.assertRegex(RUN_MATRIX.read_text(), r"(?m)^M4_SWEEPS=10\b")


class ConfigKeysTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, text):
        p = Path(self.tmp.name) / "x.c"
        p.write_text(text)
        return str(p)

    def test_literal_keys_found_and_comments_ignored(self):
        src = self.write('/* config_get_int(&cfg, "camd.old", 1, &x); */\n'
                         'rc = config_get_double(&cfg, "camd.a_ms", 0.0, &a);\n'
                         'rc = config_get_str(&cfg,\n    "scand.method", "x", buf, n);\n'
                         '// config_get_bool(&cfg, "camd.gone", 1, &b);\n'
                         'puts("config_get_int(&cfg, \\"camd.in_string\\", 1, &x)");\n')
        self.assertEqual(config_keys.collect([src]),
                         ["camd.a_ms", "run.base_seed", "run.repeat", "scand.method"])

    def test_a_key_that_is_not_a_literal_is_refused(self):
        src = self.write('rc = config_get_int(&cfg, KEY_NAME, 1, &x);\n')
        with self.assertRaises(config_keys.KeyError_):
            config_keys.collect([src])

    def test_the_real_sources_hold_the_condition_keys(self):
        known = set(config_keys.collect(config_keys.default_sources()))
        for keys in analyse.CONDITION_KEYS.values():
            for k in keys:
                self.assertIn(k, known)
        for k in ("camd.inheritance", "camd.pin_core0", "focusd.pin_core0",
                  "inspectd.load_t", "inspectd.pin_core0"):
            self.assertIn(k, known)


class MakeConfigsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.files = make_configs.configs()
        cls.parsed = {}
        for name, text in cls.files.items():
            lines = text.splitlines()
            cls.parsed[name] = (analyse.measurement_of(lines), analyse.settings_of(lines))

    def by_measurement(self):
        out = {}
        for name, (m, s) in self.parsed.items():
            out.setdefault(m, []).append((name, s))
        return out

    def conditions(self, runs):
        """Group as tools/analyse.py does: every setting but run.repeat."""
        out = {}
        for name, s in runs:
            key = tuple(sorted((k, v) for k, v in s.items() if k != "run.repeat"))
            out.setdefault(key, []).append(s)
        return out

    def test_counts_match_the_plans_table(self):
        # plan, "Measurements": m2 3 methods x backlash on/off; m3 9 conditions; m4 15
        # conditions; m5 3 faults. 3 repeats each, 5 runs per fault for m5.
        want_conditions = {"m2": 6, "m3": 9, "m4": 15, "m5": 3}
        by_m = self.by_measurement()
        self.assertEqual(sorted(by_m), ["m2", "m3", "m4", "m5"])
        for m, runs in by_m.items():
            conds = self.conditions(runs)
            self.assertEqual(len(conds), want_conditions[m], m)
            for c in conds.values():
                self.assertEqual(len(c), analyse.REQUIRED_RUNS[m], m)
        self.assertEqual(len(self.files), 18 + 27 + 45 + 15)

    def test_sweeps_or_tiles_per_run(self):
        # plan: 20-tile scans for m2 and m5; m3 scans 100 tiles (make_configs.py says why).
        for name, (m, s) in self.parsed.items():
            if m in ("m2", "m5"):
                self.assertEqual(s["scand.tiles"], "20", name)
            elif m == "m3":
                self.assertEqual(s["scand.tiles"], "100", name)
            else:
                self.assertNotIn("scand.tiles", s, name)
                self.assertEqual(s["scand.stack"], "zea/8", name)

    def test_seeds_differ_between_every_two_files(self):
        seeds = [int(s["run.base_seed"]) + int(s["run.repeat"]) for _, s in self.parsed.values()]
        self.assertEqual(len(seeds), len(set(seeds)))
        for _, s in self.parsed.values():
            self.assertGreaterEqual(int(s["run.base_seed"]), 1)
            self.assertGreaterEqual(int(s["run.repeat"]), 0)

    def test_condition_keys_are_written_out(self):
        for name, (m, s) in self.parsed.items():
            for k in analyse.CONDITION_KEYS[m]:
                self.assertIn(k, s, f"{name}: {k}")
            for k in ("camd.inheritance", "inspectd.load_t", "staged.accel_um_s2",
                      "staged.backlash_um", "camd.fps", "focusd.sweep_speed_um_s",
                      "camd.pin_core0", "focusd.pin_core0", "inspectd.pin_core0"):
                self.assertIn(k, s, f"{name}: {k}")

    def test_first_line_names_the_measurement(self):
        for name, text in self.files.items():
            self.assertRegex(text.splitlines()[0], r"^# m[2-5]: ")
            self.assertTrue(name.startswith(self.parsed[name][0] + "-"), name)

    def test_values_are_the_decided_ones(self):
        by_m = self.by_measurement()
        timing = lambda s: tuple(float(s[k]) for k in analyse.TIMING_KEYS)  # noqa: E731
        for m in ("m2", "m3", "m5"):
            for name, s in by_m[m]:
                self.assertEqual(timing(s), analyse.TIMING_SETTINGS["moderate"], name)
                self.assertEqual(float(s["staged.accel_um_s2"]), 100.0, name)
        m3 = {(float(s["inspectd.load_t"]), s["camd.inheritance"]) for _, s in by_m["m3"]}
        self.assertEqual(m3, {(0.0, "on")} | {(x, i) for x in analyse.M3_LOADS
                                              for i in ("on", "off")})
        m4 = {(s["scand.method"], float(s["staged.accel_um_s2"]), timing(s))
              for _, s in by_m["m4"]}
        want = set()
        for meth in ("clearsweep", "flowb", "flowb_ramps"):
            for a in (0.0, 25.0, 100.0):
                want.add((meth, a, analyse.TIMING_SETTINGS["moderate"]))
            for t in ("none", "large"):
                want.add((meth, 100.0, analyse.TIMING_SETTINGS[t]))
        self.assertEqual(m4, want)
        m2 = {(s["scand.method"], float(s["staged.backlash_um"])) for _, s in by_m["m2"]}
        self.assertEqual(m2, {(meth, b) for meth in ("stopgo", "flowb", "clearsweep")
                              for b in (6.9, 0.0)})
        m5 = {(s["csctl.fault"], s["csctl.fault_scan_pos"]) for _, s in by_m["m5"]}
        self.assertEqual(m5, {(f, "10") for f in analyse.FAULT_KINDS})

    def test_every_key_is_known(self):
        known = set(config_keys.collect(config_keys.default_sources()))
        self.assertEqual(make_configs.check_keys(self.files, known), [])

    def test_committed_configs_are_what_make_configs_writes(self):
        folder = REPO / "configs"
        have = {p.name: p.read_text() for p in folder.glob("*.conf")}
        self.assertEqual(have, self.files)


class RunMatrixChecksTests(unittest.TestCase):
    """tools/run_matrix on the host, for the checks it makes before starting any program. The
    programs are empty stand-ins: none of these configs gets far enough to start one."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        t = Path(self.tmp.name)
        self.bin = t / "bin"
        self.bin.mkdir()
        for p in ("staged", "superd", "camd", "focusd", "scand", "csctl", "inspectd",
                  "af_client"):
            (self.bin / p).write_text("#!/bin/sh\nexit 99\n")
            (self.bin / p).chmod(0o755)
        (t / "frames").mkdir()
        (t / "frames" / "index.txt").write_text("")
        for f in ("stacks.conf", "run-info.txt"):
            (t / f).write_text("")
        (t / "keys.txt").write_text("# keys\nrun.base_seed\nrun.repeat\ncamd.fps\n")
        self.out = t / "out"
        self.console = t / "console.txt"

    def tearDown(self):
        self.tmp.cleanup()

    def conf(self, name, text):
        p = Path(self.tmp.name) / f"{name}.conf"
        p.write_text(text)
        return str(p)

    def run_matrix(self, *configs, extra=()):
        t = self.tmp.name
        return subprocess.run(
            ["sh", str(RUN_MATRIX), *extra, "-C", str(self.console), "-b", str(self.bin),
             "-f", f"{t}/frames", "-l", f"{t}/stacks.conf", "-k", f"{t}/keys.txt",
             "-r", f"{t}/run-info.txt", "-o", str(self.out), *configs],
            capture_output=True, text=True, timeout=30)

    def test_unknown_key_fails_the_config_and_names_the_key(self):
        c = self.conf("m3-x-r1", "# m3: test\nrun.base_seed = 1\nrun.repeat = 1\n"
                      "inspectd.laod_t = 2   # misspelt, under a process not started\n"
                      "camd.fps = 30\n")
        r = self.run_matrix(c)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("unknown key(s): inspectd.laod_t", r.stdout)
        self.assertIn("m3-x-r1: unknown key(s): inspectd.laod_t",
                      (self.out / "failed.txt").read_text())
        self.assertEqual(list((self.out / "runs").iterdir()), [])
        self.assertIn("run_matrix: finished: 0 done, 0 skipped, 1 failed", self.console.read_text())

    def test_first_line_must_name_the_measurement(self):
        c = self.conf("bad-r1", "# test without a measurement\nrun.base_seed = 1\n"
                      "run.repeat = 1\n")
        r = self.run_matrix(c)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("first line is not '# mN:'", r.stdout)

    def test_finished_configs_are_skipped_and_failed_ones_too_unless_rerun(self):
        done = self.conf("m2-done-r1", "# m2: test\nrun.base_seed = 1\nrun.repeat = 1\n")
        (self.out / "runs" / "m2-done-r1").mkdir(parents=True)
        bad = self.conf("m2-bad-r1", "# m2: test\nrun.base_seed = 1\nrun.repeat = 1\nx.y = 1\n")
        r = self.run_matrix(done, bad)
        self.assertIn("m2-done-r1: skipped, already done", r.stdout)
        self.assertIn("m2-bad-r1: FAILED", r.stdout)
        r = self.run_matrix(done, bad)
        self.assertIn("m2-bad-r1: skipped, failed before", r.stdout)
        self.assertIn("finished: 0 done, 2 skipped, 0 failed; not done: m2-bad-r1", r.stdout)
        r = self.run_matrix(done, bad, extra=("-R",))
        self.assertIn("m2-bad-r1: FAILED", r.stdout)
        self.assertEqual(len((self.out / "failed.txt").read_text().splitlines()), 2)

    def test_a_config_cut_off_by_a_restart_is_failed_and_not_run_again(self):
        # A guest restart cut m3-cut-r1 off: its work folder still holds "started". run_matrix
        # must log it as failed and skip it, not start it again (a config that hangs the guest
        # every time would otherwise use up the watchdog's restarts and end the night).
        cut = self.conf("m3-cut-r1", "# m3: test\nrun.base_seed = 1\nrun.repeat = 1\n")
        work = self.out / "work" / "m3-cut-r1"
        (work / "log").mkdir(parents=True)
        (work / "started").write_text("started 2026-12-07 01:02:03\n")
        (work / "log" / "partial.txt").write_text("kept for a look\n")
        other = self.conf("m2-next-r1", "# m2: test\nrun.base_seed = 1\nrun.repeat = 1\nx.y = 1\n")
        r = self.run_matrix(cut, other)
        self.assertIn("m3-cut-r1: FAILED: interrupted by a guest restart (work/m3-cut-r1/started "
                      "was left: started 2026-12-07 01:02:03)", r.stdout)
        self.assertIn("m3-cut-r1: skipped, failed before", r.stdout)
        self.assertIn("m2-next-r1: FAILED: unknown key(s): x.y", r.stdout)
        self.assertIn("not done: m3-cut-r1 m2-next-r1", r.stdout)
        self.assertFalse(work.exists())
        moved = list((self.out / "failed").glob("m3-cut-r1-*"))
        self.assertEqual(len(moved), 1)
        self.assertEqual((moved[0] / "log" / "partial.txt").read_text(), "kept for a look\n")
        self.assertFalse((moved[0] / "started").exists())
        self.assertIn("m3-cut-r1: interrupted by a guest restart",
                      (self.out / "failed.txt").read_text())
        self.assertIn("m3-cut-r1: FAILED: interrupted", (self.out / "run_matrix.log").read_text())
        # A second start finds nothing left in work/, so nothing more is logged as interrupted.
        r = self.run_matrix(cut)
        self.assertNotIn("interrupted", r.stdout)
        self.assertEqual(len((self.out / "failed.txt").read_text().splitlines()), 2)

    def test_a_stale_pid_file_is_replaced(self):
        # After a guest restart the old pid may belong to another process: here a live "sleep",
        # which is not a run_matrix.
        self.out.mkdir()
        other = subprocess.Popen(["sleep", "30"])
        try:
            (self.out / "run_matrix.pid").write_text(f"{other.pid}\n")
            c = self.conf("bad-r1", "# no measurement\nrun.base_seed = 1\nrun.repeat = 1\n")
            r = self.run_matrix(c)
            self.assertIn(f"replacing a stale pid file (pid {other.pid} is not a running "
                          "run_matrix)", r.stdout)
            self.assertIn("finished:", r.stdout)
        finally:
            other.kill()
            other.wait()

    def test_a_live_run_matrix_keeps_the_batch(self):
        fake = Path(self.tmp.name) / "elsewhere" / "run_matrix"
        fake.parent.mkdir()
        fake.write_text("sleep 30\n")
        self.out.mkdir()
        live = subprocess.Popen(["sh", str(fake)])
        try:
            (self.out / "run_matrix.pid").write_text(f"{live.pid}\n")
            c = self.conf("bad-r1", "# no measurement\nrun.base_seed = 1\nrun.repeat = 1\n")
            r = self.run_matrix(c)
            self.assertEqual(r.returncode, 2)
            self.assertIn(f"another run_matrix (pid {live.pid}) is using", r.stderr)
            self.assertNotIn("finished:", r.stdout)
        finally:
            live.kill()
            live.wait()

    def test_watchdog_needs_a_finished_text_and_a_command(self):
        env = dict(os.environ, GUEST_DIR=self.tmp.name)
        env.pop("CLEARSWEEP_GUEST_LOCK_HELD", None)
        r = subprocess.run([str(REPO / "qnx" / "watchdog.sh"), "--", "true"], env=env,
                           capture_output=True, text=True, timeout=30)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("usage", r.stderr)


# Stand-in programs for RunMatrixHungCsctlTests. Each finds its own options in "$@" (the value
# after -p, -o and -c) and makes the paths the real program makes, under $RUN_MATRIX_TEST_DEV.
# The long-running ones remove their paths and exit 0 on SIGTERM, as the real ones do.
FAKE_ARGS = """
arg() { want=$1; shift; while [ $# -gt 0 ]; do [ "$1" = "$want" ] && { echo "$2"; return; }; shift; done; }
D=$RUN_MATRIX_TEST_DEV
"""
FAKES = {
    "superd": FAKE_ARGS + """p=$(arg -p "$@")
mkdir -p "$D/shmem"
: > "$D/shmem$p"; : > "$D/cam0"
trap 'rm -f "$D/shmem$p" "$D/cam0"; exit 0' TERM
while :; do sleep 0.1; done
""",
    "staged": """trap 'exit 0' TERM
while :; do sleep 0.1; done
""",
    "focusd": FAKE_ARGS + """mkdir -p "$D/name/local"
: > "$D/name/local/clearsweep-focusd"
trap 'rm -f "$D/name/local/clearsweep-focusd"; exit 0' TERM
while :; do sleep 0.1; done
""",
    # Hangs (never exits by itself) when its config's name holds "hang"; otherwise arms nothing.
    "csctl": FAKE_ARGS + """c=$(arg -c "$@")
case $c in *hang*) echo "csctl: hanging"; exec sleep 60 ;; esac
echo "csctl: armed"
""",
    "scand": FAKE_ARGS + """o=$(arg -o "$@")
echo "# made-up stand-in output" > "$o/scand-tile.csv"
echo "scand: position 1, tile 0, attempt 1 (first): ok"
""",
}


class RunMatrixHungCsctlTests(unittest.TestCase):
    """tools/run_matrix through a whole measurement-5 config with stand-in programs: a csctl that
    hangs is killed at the config's time limit, the config fails, and the batch moves on to the
    next config, which passes (m14 review: csctl fault had no time limit)."""

    LIMIT_S = 2

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        t = Path(self.tmp.name)
        self.bin = t / "bin"
        self.bin.mkdir()
        for p in ("staged", "superd", "camd", "focusd", "scand", "csctl", "inspectd",
                  "af_client"):
            (self.bin / p).write_text("#!/bin/sh\n" + FAKES.get(p, "exit 99\n"))
            (self.bin / p).chmod(0o755)
        (t / "frames").mkdir()
        (t / "frames" / "index.txt").write_text("")
        for f in ("stacks.conf", "run-info.txt"):
            (t / f).write_text("")
        (t / "keys.txt").write_text("run.base_seed\nrun.repeat\ncsctl.fault\n")
        self.dev = t / "dev"
        self.dev.mkdir()
        self.out = t / "out"

    def tearDown(self):
        subprocess.run(["pkill", "-f", f"{self.bin}/"], capture_output=True)
        self.tmp.cleanup()

    def conf(self, name):
        p = Path(self.tmp.name) / f"{name}.conf"
        p.write_text("# m5: test\nrun.base_seed = 1\nrun.repeat = 1\ncsctl.fault = crash\n")
        return str(p)

    def test_hung_csctl_fails_its_config_and_the_batch_moves_on(self):
        t = self.tmp.name
        env = dict(os.environ, RUN_MATRIX_TEST_DEV=str(self.dev),
                   RUN_MATRIX_TEST_LIMIT_S=str(self.LIMIT_S))
        hung, good = self.conf("m5-hang-r1"), self.conf("m5-good-r1")
        r = subprocess.run(
            ["sh", str(RUN_MATRIX), "-C", f"{t}/console.txt", "-b", str(self.bin),
             "-f", f"{t}/frames", "-l", f"{t}/stacks.conf", "-k", f"{t}/keys.txt",
             "-r", f"{t}/run-info.txt", "-o", str(self.out), hung, good],
            capture_output=True, text=True, timeout=60, env=env)
        out = r.stdout
        # The hung csctl was killed at the limit, and its config failed with that reason.
        self.assertIn("[1/2] m5-hang-r1: FAILED: ran past its time limit", out)
        self.assertIn("csctl fault exited with 137 (time limit): csctl: hanging", out)
        failed = (self.out / "failed.txt").read_text()
        self.assertIn("m5-hang-r1", failed)
        self.assertNotIn("m5-good-r1", failed)
        self.assertEqual(len(list((self.out / "failed").glob("m5-hang-r1-*"))), 1)
        # The batch moved on: the next config ran its scan and passed.
        self.assertIn("[2/2] m5-good-r1: started", out)
        self.assertTrue((self.out / "runs" / "m5-good-r1" / "log" / "scand-tile.csv").exists())
        self.assertEqual((self.out / "runs" / "m5-good-r1" / "csctl.out").read_text(),
                         "csctl: armed\n")
        self.assertIn("finished: 1 done, 0 skipped, 1 failed", out)
        self.assertNotEqual(r.returncode, 0)
        # Every stand-in stopped and removed its paths.
        self.assertEqual(sorted(str(p.relative_to(self.dev)) for p in self.dev.rglob("*")
                                if p.is_file()), [])


if __name__ == "__main__":
    unittest.main()
