"""Host tests for the guest scripts in qnx/ that need no QNX guest: the guest lock and the
scripts' argument checks. Each test points GUEST_DIR at a fresh temporary folder, so it never
touches the real guest or its lock."""

import os
import subprocess
import tempfile
import time
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QNX = os.path.join(REPO, "qnx")

# Takes the guest lock, writes "<name> start <time>", holds it for 1 s, writes "<name> end <time>".
HOLD = """
. "{qnx}/common.sh"
guest_lock
echo "$1 start $(date +%s.%N)" >> "$2"
sleep 1
echo "$1 end $(date +%s.%N)" >> "$2"
"""


class GuestScriptTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.env = dict(os.environ, GUEST_DIR=self.tmp.name)
        self.env.pop("CLEARSWEEP_GUEST_LOCK_HELD", None)

    def tearDown(self):
        self.tmp.cleanup()

    def run_script(self, name, *args):
        return subprocess.run([os.path.join(QNX, name), *args], env=self.env,
                              capture_output=True, text=True, timeout=30)

    def test_two_lock_holders_run_one_after_the_other(self):
        log = os.path.join(self.tmp.name, "log")
        script = HOLD.format(qnx=QNX)
        procs = [subprocess.Popen(["bash", "-c", script, "bash", name, log], env=self.env,
                                  stderr=subprocess.PIPE, text=True)
                 for name in ("A", "B")]
        errs = [p.communicate(timeout=30)[1] for p in procs]
        self.assertEqual([p.returncode for p in procs], [0, 0])
        with open(log) as f:
            events = [line.split() for line in f]
        self.assertEqual(len(events), 4)
        # Whoever started first must end before the other starts.
        self.assertEqual(events[0][0], events[1][0])
        self.assertEqual([e[1] for e in events], ["start", "end", "start", "end"])
        self.assertLessEqual(float(events[1][2]), float(events[2][2]))
        self.assertIn("waiting for the lock", "".join(errs))

    def test_lock_holder_children_do_not_wait_for_it(self):
        # A script holding the lock calls another script that takes it too (as qnx-test.sh
        # calls deploy.sh); the inner one must not wait for its own parent.
        script = (f'. "{QNX}/common.sh"; guest_lock; '
                  f'bash -c \'. "{QNX}/common.sh"; guest_lock; echo inner-ok\'')
        r = subprocess.run(["bash", "-c", script], env=self.env, capture_output=True,
                           text=True, timeout=10)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.strip(), "inner-ok")

    def test_lock_released_when_holder_exits(self):
        script = f'. "{QNX}/common.sh"; guest_lock; echo ok'
        for _ in range(2):
            start = time.monotonic()
            r = subprocess.run(["bash", "-c", script], env=self.env, capture_output=True,
                               text=True, timeout=10)
            self.assertEqual(r.stdout.strip(), "ok")
            self.assertLess(time.monotonic() - start, 5)

    def test_guest_sh_needs_one_command(self):
        for args in ([], [""], ["a", "b"]):
            r = self.run_script("guest.sh", *args)
            self.assertEqual(r.returncode, 1)
            self.assertIn("usage", r.stderr)

    def test_guest_sh_refuses_when_guest_not_running(self):
        r = self.run_script("guest.sh", "uname -a")
        self.assertEqual(r.returncode, 1)
        self.assertIn("not running", r.stderr)

    def test_deploy_checks_its_arguments(self):
        self.assertIn("usage", self.run_script("deploy.sh").stderr)
        self.assertIn("usage", self.run_script("deploy.sh", "-d").stderr)
        self.assertIn("absolute", self.run_script("deploy.sh", "-d", "rel", __file__).stderr)
        r = self.run_script("deploy.sh", os.path.join(self.tmp.name, "missing"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("no such file", r.stderr)

    def test_deploy_frames_checks_its_arguments(self):
        frames = os.path.join(self.tmp.name, "frames")
        os.mkdir(frames)
        stacks = os.path.join(self.tmp.name, "stacks.conf")
        with open(stacks, "w") as f:
            f.write("USAF/11\n")
        self.assertIn("usage", self.run_script("deploy-frames.sh").stderr)
        self.assertIn("usage", self.run_script("deploy-frames.sh", frames).stderr)
        r = self.run_script("deploy-frames.sh", frames, stacks)
        self.assertEqual(r.returncode, 1)
        self.assertIn("no index.txt", r.stderr)
        with open(os.path.join(frames, "index.txt"), "w") as f:
            f.write("# index\n")
        r = self.run_script("deploy-frames.sh", frames, stacks + ".missing")
        self.assertEqual(r.returncode, 1)
        self.assertIn("no such file", r.stderr)
        r = self.run_script("deploy-frames.sh", frames, stacks)
        self.assertEqual(r.returncode, 1)
        self.assertIn("not running", r.stderr)

    def test_stop_when_not_running_is_fine(self):
        r = self.run_script("stop-guest.sh")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("not running", r.stdout)

    def test_run_info_refuses_when_guest_not_running(self):
        r = self.run_script("run-info.sh", os.path.join(self.tmp.name, "run-info.txt"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("not running", r.stderr)

    def make_fake_disk(self):
        out = os.path.join(self.tmp.name, "image", "output")
        os.makedirs(out)
        disk = os.path.join(out, "disk-qemu")
        with open(disk, "w") as f:
            f.write("existing disk")
        return disk

    def test_image_refuses_when_disk_exists(self):
        disk = self.make_fake_disk()
        for force in (None, "", "0", "yes"):
            if force is None:
                self.env.pop("FORCE", None)
            else:
                self.env["FORCE"] = force
            r = self.run_script("build-image.sh")
            self.assertEqual(r.returncode, 1, (force, r.stderr))
            self.assertIn("FORCE=1", r.stderr)
            with open(disk) as f:
                self.assertEqual(f.read(), "existing disk")

    def test_image_force_gets_past_the_refusal(self):
        # With FORCE=1 the script goes on to the SDP step; an SDP path that does not exist
        # stops it there, so nothing is built and the fake disk is untouched.
        disk = self.make_fake_disk()
        self.env.update(FORCE="1", QNX_ENV=os.path.join(self.tmp.name, "no-sdp-env.sh"))
        r = self.run_script("build-image.sh")
        self.assertEqual(r.returncode, 1)
        self.assertNotIn("already exists", r.stderr)
        self.assertIn("environment script not found", r.stderr)
        with open(disk) as f:
            self.assertEqual(f.read(), "existing disk")

    def test_make_image_refuses_when_disk_exists(self):
        self.make_fake_disk()
        r = subprocess.run(["make", "-s", "-C", REPO, "image"], env=self.env,
                           capture_output=True, text=True, timeout=30)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("FORCE=1", r.stderr)

    def test_start_refuses_without_image(self):
        r = self.run_script("start-guest.sh")
        self.assertEqual(r.returncode, 1)
        self.assertIn("make image", r.stderr)


if __name__ == "__main__":
    unittest.main()
