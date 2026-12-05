"""Host tests for bench/run.sh and bench/checks/run.sh that need no QNX guest: argument checks,
and that a refused run writes nothing to its output folder. GUEST_DIR points at a fresh
temporary folder, so the real guest and its lock are never touched."""

import os
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRIPTS = [os.path.join(REPO, "bench", "run.sh"), os.path.join(REPO, "bench", "checks", "run.sh")]


class BenchScriptTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.env = dict(os.environ, GUEST_DIR=self.tmp.name)
        self.env.pop("CLEARSWEEP_GUEST_LOCK_HELD", None)

    def tearDown(self):
        self.tmp.cleanup()

    def run_script(self, script, *args):
        return subprocess.run([script, *args], env=self.env, capture_output=True, text=True,
                              timeout=60)

    def test_usage(self):
        for script in SCRIPTS:
            for args in ([], ["a", "b"], [""]):
                r = self.run_script(script, *args)
                self.assertEqual(r.returncode, 1, (script, args))
                self.assertIn("usage", r.stderr)

    def test_refused_run_writes_nothing(self):
        # With no guest running (GUEST_DIR is empty), each script stops at one of its checks
        # (not built, worktree changes, build or run-info not from HEAD, guest not running)
        # before it runs anything, and the output folder is not created.
        for script in SCRIPTS:
            out = os.path.join(self.tmp.name, "out")
            r = self.run_script(script, out)
            self.assertEqual(r.returncode, 1, r.stderr)
            self.assertFalse(os.path.exists(out))


if __name__ == "__main__":
    unittest.main()
