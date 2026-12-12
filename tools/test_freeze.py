#!/usr/bin/env python3
# Tests for freeze.py on made-up TEST DATA batches: same bytes twice, each refusal, stopped/.
import io
import os
import shutil
import sys
import tarfile
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
# noqa: E402
import freeze
# noqa: E402
import test_analyse as ta

DONE = ["m2-a-r1", "m2-a-r2"]
STOPPED = sorted(freeze.STOPPED_CONFIGS)
OTHER_COMMIT = "fedcba9876543210fedcba9876543210fedcba98"


# One config folder: run.txt naming the config, a log CSV that passes the checker and a .out file.
def write_config(folder, name, commit=ta.FAKE_COMMIT):
    (folder / "log").mkdir(parents=True)
    (folder / "run.txt").write_text(f"config = {name}\nmeasurement = m2\n")
    cfg = [f"# m2: {ta.TEST_LINE}", "run.base_seed = 10", "run.repeat = 1"]
    text = ta.stamped("staged-move", f"{name}.conf", cfg, 11,
                      [{"t0_ns": 1, "kind": "move_xy", "tile": 0}], writer="staged")
    (folder / "log" / "staged-move.csv").write_text(text.replace(ta.FAKE_COMMIT, commit))
    (folder / "staged.out").write_text(f"staged: {name} test output\n")


def run_main(*args):
    out = io.StringIO()
    with redirect_stdout(out), redirect_stderr(out):
        rc = freeze.main(list(args))
    return rc, out.getvalue()


class Base(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.configs = self.root / "configs"
        self.configs.mkdir()
        for name in DONE + STOPPED:
            (self.configs / f"{name}.conf").write_text("# test\n")
        write_config(self.root / "final/runs" / DONE[0], DONE[0])
        write_config(self.root / "finalb/runs" / DONE[1], DONE[1])
        for n, name in enumerate(STOPPED):
            write_config(self.root / "final-failed" / f"{name}-{1000 + n}", name)

    def tearDown(self):
        self.tmp.cleanup()

    def freeze(self, out="out", extra_done=()):
        args = ["freeze", "--done", str(self.root / "final"), "--done", str(self.root / "finalb")]
        for d in extra_done:
            args += ["--done", str(d)]
        args += ["--stopped", str(self.root / "final-failed"), "--configs", str(self.configs),
                 "--work", str(self.root / "work"), "--out", str(self.root / out)]
        return run_main(*args)


class TestFreeze(Base):
    def test_two_builds_same_bytes(self):
        self.assertEqual(self.freeze("a")[0], 0)
        self.assertEqual(self.freeze("b")[0], 0)
        for name in (freeze.ARCHIVE_NAME, freeze.MANIFEST_NAME):
            self.assertEqual((self.root / "a" / name).read_bytes(),
                             (self.root / "b" / name).read_bytes(), name)

    def test_stopped_folders_under_stopped(self):
        self.freeze()
        with tarfile.open(self.root / "out" / freeze.ARCHIVE_NAME) as tar:
            names = tar.getnames()
            infos = tar.getmembers()
        self.assertEqual(names, sorted(names))
        for name in STOPPED:
            self.assertIn(f"stopped/{name}/log/staged-move.csv", names)
        self.assertIn(f"runs/{DONE[0]}/run.txt", names)
        self.assertIn(freeze.BATCHES_FILE, names)
        self.assertTrue(all(i.mtime == freeze.FIXED_MTIME_S and i.uid == 0 and i.gid == 0
                            and i.uname == "" for i in infos))

    def test_manifest_counts(self):
        self.freeze()
        lines = (self.root / "out" / freeze.MANIFEST_NAME).read_text().splitlines()
        for want in (f"git_commit: {ta.FAKE_COMMIT}", "configs done: 2", "configs stopped: 3",
                     "csv files: 5", "batches: final (done, 1 configs); finalb (done, 1 configs); "
                     "final-failed (stopped, 3 configs)"):
            self.assertIn(want, lines)
        self.assertTrue(any(l.endswith(f"  runs/{DONE[0]}/log/staged-move.csv") for l in lines))

    def test_check_and_unfreeze(self):
        self.freeze()
        archive, manifest = self.root / "out" / freeze.ARCHIVE_NAME, self.root / "out/MANIFEST.txt"
        rc, out = run_main("check", "--archive", str(archive), "--manifest", str(manifest),
                           "--work", str(self.root / "chk"))
        self.assertEqual(rc, 0, out)
        manifest.write_text(manifest.read_text().replace("configs done: 2", "configs done: 3"))
        rc, out = run_main("check", "--archive", str(archive), "--manifest", str(manifest),
                           "--work", str(self.root / "chk"))
        self.assertEqual(rc, 1)
        self.assertIn("configs done: 3", out)
        rc, _ = run_main("unfreeze", "--archive", str(archive), "--out", str(self.root / "un"))
        self.assertEqual(rc, 0)
        self.assertTrue((self.root / "un/stopped" / STOPPED[0] / "run.txt").is_file())


class TestRefusals(Base):
    def refused(self, why, **kw):
        rc, out = self.freeze(**kw)
        self.assertEqual(rc, 1, out)
        self.assertIn(why, out)
        self.assertFalse((self.root / "out").exists(), "something was written")

    def test_csv_fails_check(self):
        p = self.root / "final/runs" / DONE[0] / "log/staged-move.csv"
        p.write_text(p.read_text().replace("# kvm: on", "# kvm: maybe"))
        self.refused("kvm 'maybe'")

    def test_config_twice(self):
        write_config(self.root / "extra/runs" / DONE[0], DONE[0])
        self.refused(f"config {DONE[0]} appears twice", extra_done=[self.root / "extra"])

    def test_config_missing(self):
        (self.configs / "m2-b-r1.conf").write_text("# test\n")
        self.refused("1 configs of configs/ are missing: m2-b-r1")

    def test_stopped_config_as_done(self):
        write_config(self.root / "extra/runs" / STOPPED[0], STOPPED[0])
        rc, out = self.freeze(extra_done=[self.root / "extra"])
        self.assertEqual(rc, 1)
        self.assertIn("must be present as stopped scans", out)
        self.assertFalse((self.root / "out").exists())

    def test_other_config_stopped(self):
        (self.configs / "m2-c-r1.conf").write_text("# test\n")
        write_config(self.root / "final-failed/m2-c-r1-5", "m2-c-r1")
        self.refused("only the m3 4 x T inheritance-off configs may be stopped scans, not: m2-c-r1")

    def test_stopped_config_missing(self):
        shutil.rmtree(self.root / "final-failed" / f"{STOPPED[0]}-1000")
        self.refused(f"missing: {STOPPED[0]}")

    def test_two_commits(self):
        p = self.root / "finalb/runs" / DONE[1]
        shutil.rmtree(p)
        write_config(p, DONE[1], commit=OTHER_COMMIT)
        self.refused("git_commit stamps, not one")

    def test_unknown_config(self):
        write_config(self.root / "extra/runs/m9-x-r1", "m9-x-r1")
        self.refused("which is not in configs/", extra_done=[self.root / "extra"])


if __name__ == "__main__":
    unittest.main()
