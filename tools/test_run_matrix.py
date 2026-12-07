"""Host tests for task 14's run tooling, with no QNX guest: the config list (tools/make_configs.py),
the list of known keys (tools/config_keys.py), the time limits against camd's and inspectd's
in-memory logs, and tools/run_matrix's checks that run before any program starts (unknown keys,
the measurement line, skipping finished and failed configs). Made-up inputs only."""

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

    def test_watchdog_needs_a_finished_text_and_a_command(self):
        env = dict(os.environ, GUEST_DIR=self.tmp.name)
        env.pop("CLEARSWEEP_GUEST_LOCK_HELD", None)
        r = subprocess.run([str(REPO / "qnx" / "watchdog.sh"), "--", "true"], env=env,
                           capture_output=True, text=True, timeout=30)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("usage", r.stderr)


if __name__ == "__main__":
    unittest.main()
