# Host tests for qnx/ scripts: the guest lock, argument and disk descriptor checks, on a temporary
# GUEST_DIR.

import os
import subprocess
import tempfile
import time
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
QNX = os.path.join(REPO, "qnx")

# Takes the guest lock, writes "<name> start <time>", holds it for 1 s, writes "<name> end <time>".
HOLD = '''
. "{qnx}/common.sh"
guest_lock
echo "$1 start $(date +%s.%N)" >> "$2"
sleep 1
echo "$1 end $(date +%s.%N)" >> "$2"
'''

# A fake data file of 4 sectors (2048 bytes) and the descriptor fix-vmdk.sh writes for it.
DATA_BYTES = 2048
GOOD_VMDK = ('# Disk DescriptorFile\nversion=1\nCID=fffffffe\nparentCID=ffffffff\n'
             'createType="monolithicFlat"\n\n# Extent description\nRW 4 FLAT "disk-qemu" 0\n')

# Each broken descriptor and a phrase its one-line message must contain.
BAD_VMDKS = {
    "two parentCID": (GOOD_VMDK.replace("parentCID=ffffffff\n", "parentCID=ffffffff\n" * 2),
                      "more than one parentCID="),
    "no CID": (GOOD_VMDK.replace("CID=fffffffe\n", ""), "no CID="),
    "CID after parentCID": (GOOD_VMDK.replace("CID=fffffffe\nparentCID=ffffffff\n",
                                              "parentCID=ffffffff\nCID=fffffffe\n"),
                            "comes after"),
    "cut-off extent": (GOOD_VMDK.replace('RW 4 FLAT "disk-qemu" 0\n', 'RW 4 FLAT "disk-'),
                       "cut off"),
    "wrong sector count": (GOOD_VMDK.replace("RW 4 ", "RW 5 "), "says 5 sectors"),
    "over 512 bytes": (GOOD_VMDK + "#" * 400 + "\n", "more than 512"),
    "two CID": (GOOD_VMDK.replace("CID=fffffffe\n", "CID=fffffffe\n" * 2), "more than one CID="),
    "no createType": (GOOD_VMDK.replace('createType="monolithicFlat"\n', ""), "no createType"),
    "two extents": (GOOD_VMDK.replace('RW 4 FLAT "disk-qemu" 0\n', 'RW 4 FLAT "disk-qemu" 0\n' * 2),
                    "more than one extent line"),
}


class GuestScriptTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        # The main checkout is a temporary folder too, so a running measurement guest is not seen.
        self.env = dict(os.environ, GUEST_DIR=self.tmp.name, MAIN_DIR=self.tmp.name)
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

    def make_fake_image(self, vmdk_text, data_bytes=DATA_BYTES):
        out = os.path.join(self.tmp.name, "image", "output")
        os.makedirs(out, exist_ok=True)
        data = os.path.join(out, "disk-qemu")
        with open(data, "wb") as f:
            f.write(bytes(range(256)) * (data_bytes // 256) + b"x" * (data_bytes % 256))
        # An old modification time, so a write to the data file would show.
        os.utime(data, ns=(1_000_000_000_000_000_000, 1_000_000_000_000_000_000))
        desc = data + ".vmdk"
        # A fresh image has no backup from an earlier case.
        if os.path.exists(desc + ".bak"):
            os.remove(desc + ".bak")
        with open(desc, "w") as f:
            f.write(vmdk_text)
        return desc, data

    def vmdk_check(self, desc):
        return subprocess.run(["bash", "-c", f'. "{QNX}/common.sh"; vmdk_check "$1"', "bash", desc],
                              env=self.env, capture_output=True, text=True, timeout=10)

    def test_vmdk_check_passes_a_good_descriptor(self):
        desc, _ = self.make_fake_image(GOOD_VMDK)
        r = self.vmdk_check(desc)
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertEqual(r.stdout, "")

    def test_vmdk_check_passes_qemu_nul_padding(self):
        # QEMU writes the descriptor back as 512 bytes, padded with NUL bytes.
        desc, _ = self.make_fake_image(GOOD_VMDK.replace("fffffffe", "c6603921"))
        with open(desc, "ab") as f:
            f.write(b"\0" * (512 - os.path.getsize(desc)))
        self.assertEqual(self.vmdk_check(desc).returncode, 0)

    def test_vmdk_check_names_each_problem(self):
        for case, (text, phrase) in BAD_VMDKS.items():
            with self.subTest(case=case):
                desc, _ = self.make_fake_image(text)
                with open(desc) as f:
                    before = f.read()
                r = self.vmdk_check(desc)
                self.assertEqual(r.returncode, 1)
                self.assertEqual(len(r.stdout.splitlines()), 1, r.stdout)
                self.assertIn(phrase, r.stdout)
                with open(desc) as f:
                    self.assertEqual(f.read(), before)

    def test_vmdk_check_messages_differ(self):
        msgs = set()
        for text, _ in BAD_VMDKS.values():
            desc, _ = self.make_fake_image(text)
            msgs.add(self.vmdk_check(desc).stdout.split(": ", 1)[1])
        self.assertEqual(len(msgs), len(BAD_VMDKS))

    def test_fix_vmdk_repairs_each_bad_case(self):
        for case, (text, _) in BAD_VMDKS.items():
            with self.subTest(case=case):
                desc, data = self.make_fake_image(text)
                with open(data, "rb") as f:
                    data_bytes = f.read()
                data_mtime = os.stat(data).st_mtime_ns
                r = self.run_script("fix-vmdk.sh")
                self.assertEqual(r.returncode, 0, r.stderr)
                with open(desc) as f:
                    self.assertEqual(f.read(), GOOD_VMDK)
                with open(desc + ".bak") as f:
                    self.assertEqual(f.read(), text)
                self.assertEqual(self.vmdk_check(desc).returncode, 0)
                with open(data, "rb") as f:
                    self.assertEqual(f.read(), data_bytes)
                self.assertEqual(os.stat(data).st_mtime_ns, data_mtime)

    def test_vmdk_check_reads_sector_count_as_decimal(self):
        # 10 sectors written "010": read as octal it would be 8 and fail.
        desc, _ = self.make_fake_image(GOOD_VMDK.replace("RW 4 ", "RW 010 "), data_bytes=5120)
        r = self.vmdk_check(desc)
        self.assertEqual(r.returncode, 0, r.stdout)

    def test_fix_vmdk_keeps_an_existing_backup(self):
        desc, _ = self.make_fake_image(BAD_VMDKS["two CID"][0])
        with open(desc + ".bak", "w") as f:
            f.write("earlier backup\n")
        r = self.run_script("fix-vmdk.sh")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("already exists and is kept", r.stdout)
        with open(desc + ".bak") as f:
            self.assertEqual(f.read(), "earlier backup\n")
        with open(desc) as f:
            self.assertEqual(f.read(), GOOD_VMDK)

    def test_fix_vmdk_refuses_part_sectors(self):
        bad = BAD_VMDKS["two parentCID"][0]
        desc, _ = self.make_fake_image(bad, data_bytes=DATA_BYTES + 100)
        r = self.run_script("fix-vmdk.sh")
        self.assertEqual(r.returncode, 1)
        self.assertIn("not a whole number", r.stderr)
        with open(desc) as f:
            self.assertEqual(f.read(), bad)
        self.assertFalse(os.path.exists(desc + ".bak"))

    def test_start_refuses_bad_descriptor_before_qemu(self):
        desc, _ = self.make_fake_image(BAD_VMDKS["two parentCID"][0])
        out = os.path.dirname(desc)
        open(os.path.join(out, "ifs.bin"), "w").close()
        os.makedirs(os.path.join(self.tmp.name, "image", "local"))
        with open(os.path.join(self.tmp.name, "image", "local", "options"), "w") as f:
            f.write("OPT_MACADDR='52:54:00:00:00:01'\n")
        # A stand-in for QEMU that leaves a mark if it is ever run.
        marker = os.path.join(self.tmp.name, "qemu-ran")
        fake_qemu = os.path.join(self.tmp.name, "fake-qemu")
        with open(fake_qemu, "w") as f:
            f.write(f"#!/bin/sh\ntouch '{marker}'\n")
        os.chmod(fake_qemu, 0o755)
        self.env["QEMU_BIN"] = fake_qemu
        r = self.run_script("start-guest.sh")
        self.assertEqual(r.returncode, 1)
        lines = r.stderr.splitlines()
        self.assertIn("more than one parentCID=", lines[0])
        self.assertIn("make fix-vmdk", lines[1])
        self.assertFalse(os.path.exists(marker))
        self.assertFalse(os.path.exists(os.path.join(self.tmp.name, "serial.log")))


if __name__ == "__main__":
    unittest.main()


class SecpolGuestTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.main = os.path.join(self.tmp.name, "qnx-guest")
        self.secpol = os.path.join(self.tmp.name, "qnx-guest-secpol")
        self.env = dict(os.environ, MAIN_DIR=self.tmp.name, GUEST_DIR=self.secpol)
        for k in ("CLEARSWEEP_GUEST_LOCK_HELD", "GUEST_SSH_PORT", "GUEST_HTTP_PORT", "SECPOL_MODE",
                  "SECPOL_POLICY"):
            self.env.pop(k, None)
        self.sleeper = None

    def tearDown(self):
        if self.sleeper:
            self.sleeper.kill()
            self.sleeper.wait()
        self.tmp.cleanup()

    def ports(self, guest_dir):
        env = dict(self.env, GUEST_DIR=guest_dir)
        show = f'. "{QNX}/config.sh"; echo "$GUEST_SSH_PORT $GUEST_HTTP_PORT"'
        r = subprocess.run(["bash", "-c", show], env=env, capture_output=True, text=True,
                           timeout=10)
        return r.stdout.split()

    def test_each_guest_has_its_own_ports(self):
        self.assertEqual(self.ports(self.main), ["10022", "8080"])
        self.assertEqual(self.ports(self.secpol), ["10023", "8081"])
        # A relative path names the same folder.
        rel = os.path.relpath(self.secpol)
        self.assertEqual(self.ports(rel), ["10023", "8081"])

    def test_secpol_guest_refuses_to_start_beside_the_main_guest(self):
        # A stand-in for the main guest's QEMU: a process whose name starts with "qemu".
        fake = os.path.join(self.tmp.name, "qemu-fake")
        with open("/bin/sleep", "rb") as src, open(fake, "wb") as dst:
            dst.write(src.read())
        os.chmod(fake, 0o755)
        self.sleeper = subprocess.Popen([fake, "30"])
        os.makedirs(self.main)
        with open(os.path.join(self.main, "qemu.pid"), "w") as f:
            f.write(f"{self.sleeper.pid}\n")
        marker = os.path.join(self.tmp.name, "qemu-ran")
        fake_qemu = os.path.join(self.tmp.name, "fake-qemu")
        with open(fake_qemu, "w") as f:
            f.write(f"#!/bin/sh\ntouch '{marker}'\n")
        os.chmod(fake_qemu, 0o755)
        self.env["QEMU_BIN"] = fake_qemu
        r = subprocess.run([os.path.join(QNX, "start-guest.sh")], env=self.env,
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 1)
        self.assertIn("the measurement guest", r.stderr)
        self.assertIn(str(self.sleeper.pid), r.stderr)
        self.assertFalse(os.path.exists(marker))

    def test_main_guest_is_never_built_with_a_policy(self):
        env = dict(self.env, GUEST_DIR=self.main, SECPOL_MODE="open",
                   SECPOL_POLICY=os.path.join(REPO, "secpol", "clearsweep.policy"))
        r = subprocess.run([os.path.join(QNX, "build-image.sh")], env=env,
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 1)
        self.assertIn("never built with a policy", r.stderr)
        self.assertFalse(os.path.exists(os.path.join(self.main, "image")))

    def test_build_image_checks_the_policy_mode(self):
        env = dict(self.env, SECPOL_MODE="develop")
        r = subprocess.run([os.path.join(QNX, "build-image.sh")], env=env,
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(r.returncode, 1)
        self.assertIn("open or secure", r.stderr)
