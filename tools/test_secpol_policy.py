# Host tests for secpol/clearsweep.policy: every statement has a reason above it, and the rules
# say who may register, reach, move and read the stage as intended.

import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
POLICY = os.path.join(REPO, "secpol", "clearsweep.policy")


# Returns (first line number, text) for each statement: everything up to a ';' outside braces,
# comments removed.
def statements(text):
    out, cur, depth, start = [], "", 0, None
    for n, line in enumerate(text.splitlines(), 1):
        code = line.split("#", 1)[0]
        for ch in code:
            if start is None and not ch.isspace():
                start = n
            cur += ch
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
            elif ch == ";" and depth == 0:
                out.append((start, " ".join(cur.split())))
                cur, start = "", None
        cur += " "
    return out


# The subject types of an allow subject, written as one name or a brace list { a b }.
def subjects(subj):
    return set(subj.strip("{} ").split())


# Types given channel_connect to staged_t by an ability rule, in either subject form.
def stage_reachers(stmts):
    reach = set()
    for _, s in stmts:
        m = re.match(r"allow (\{[^}]*\}|\w+) self ?: ?ability \{(.*)\};", s)
        if not m:
            continue
        for lst in re.findall(r"channel_connect:([\w,]+)", m.group(2)):
            if "staged_t" in lst.split(","):
                reach |= subjects(m.group(1))
    return reach


class PolicyTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(POLICY) as f:
            cls.text = f.read()
        cls.lines = cls.text.splitlines()
        cls.stmts = statements(cls.text)

    def test_every_statement_has_a_comment_above(self):
        bare = [n for n, _ in self.stmts if not self.lines[n - 2].lstrip().startswith("#")]
        self.assertEqual(bare, [], f"statements with no comment line above, at lines {bare}")

    # Every type allowed to attach the path, from allow_attach statements.
    def attachers(self, path):
        who = set()
        for _, s in self.stmts:
            m = re.match(r"allow_attach (\w+) (.*);", s)
            if m and re.search(r"(^|[\s{:])" + re.escape(path) + r"([\s};]|$)", m.group(2)):
                who.add(m.group(1))
        return who

    def test_only_staged_registers_the_stage_and_only_camd_the_camera(self):
        self.assertEqual(self.attachers("/dev/focus"), {"staged_t"})
        self.assertEqual(self.attachers("/dev/focus_sim"), {"staged_t"})
        self.assertEqual(self.attachers("/dev/cam0"), {"camd_t"})

    # Types granted a clearsweep_stage permission on staged_t.
    def stage_perm(self, perm):
        who = set()
        for _, s in self.stmts:
            m = re.match(r"allow (\{[^}]*\}|\w+) staged_t ?: ?clearsweep_stage (\{[^}]*\}|\w+);", s)
            if m and perm in m.group(2).strip("{} ").split():
                who |= subjects(m.group(1))
        return who

    def test_only_focusd_and_scand_move_and_only_camd_reads_true_z(self):
        self.assertEqual(self.stage_perm("move"), {"focusd_t", "scand_t"})
        self.assertEqual(self.stage_perm("true_z"), {"camd_t"})

    # Fails the test if a type other than staged's own clients may connect to staged.
    def check_stage_reach(self, stmts):
        reach = stage_reachers(stmts)
        self.assertEqual(reach & {"inspectd_t", "httpd_t", "csctl_t"}, set())
        self.assertEqual(reach, {"focusd_t", "scand_t", "camd_t", "superd_t", "user_root_t"})

    def test_inspectd_httpd_and_csctl_cannot_reach_the_stage(self):
        self.check_stage_reach(self.stmts)

    # A brace-list subject must be read too, or such a rule would pass the check unseen.
    def test_brace_list_subject_reaching_the_stage_fails_the_check(self):
        bad = self.text + (
            "\n# test only\n"
            "allow { httpd_t inspectd_t } self:ability { channel_connect:staged_t };\n"
        )
        with self.assertRaises(AssertionError):
            self.check_stage_reach(statements(bad))
        self.assertTrue({"httpd_t", "inspectd_t"} <= stage_reachers(statements(bad)))


if __name__ == "__main__":
    unittest.main()
