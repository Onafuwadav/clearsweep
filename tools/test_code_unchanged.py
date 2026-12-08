#!/usr/bin/env python3
# Host tests for tools/code_unchanged.py on a throwaway git repository: comment-only and
# docstring changes pass, a one-character code change fails.
import contextlib
import io
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
# noqa: E402
import code_unchanged

C_SRC = '''/''' '''*
 * demo.c: a block comment
 */
#include <stdio.h>
#define N 3 /''' '''* three */

int twice(int x) { return 2 * x; } // beside
const char *s = "a  /''' '''* kept */  b";
'''
PY_SRC = '''#!/usr/bin/env python3
\"\"\"Module docstring.\"\"\"
import os


def f(x):
    \"\"\"Doubles x.\"\"\"
    return 2 * x  # beside
'''
SH_SRC = '''#!/usr/bin/env bash
# what it does
set -e
echo hi   # trailing
'''
MK_SRC = '''# a makefile
all:
\t@echo done
'''


class CodeUnchangedTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = self.tmp.name
        self.git("init", "-q")
        self.git("config", "user.email", "test@example.invalid")
        self.git("config", "user.name", "test")
        self.write("demo.c", C_SRC)
        self.write("tool.py", PY_SRC)
        self.write("run.sh", SH_SRC)
        self.write("Makefile", MK_SRC)
        self.write("a.conf", "key = 1   # why\n")
        self.write("data.csv", "a,b\n1,2\n")
        self.write("notes.md", "# notes\n")
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "base")
        self.base = self.git("rev-parse", "HEAD").strip()

    def tearDown(self):
        self.tmp.cleanup()

    def git(self, *args):
        return subprocess.run(["git", "-C", self.repo, *args], check=True, capture_output=True,
                              text=True).stdout

    def write(self, name, text):
        Path(self.repo, name).write_text(text)

    def edit(self, name, old, new):
        p = Path(self.repo, name)
        text = p.read_text()
        self.assertIn(old, text)
        p.write_text(text.replace(old, new, 1))

    def found(self):
        return [p for p, _ in code_unchanged.differing(self.repo, self.base)]

    def test_unchanged_passes(self):
        self.assertEqual(self.found(), [])

    def test_comment_only_changes_pass(self):
        self.edit("demo.c", "/" "*\n * demo.c: a block comment\n */", "// demo.c: now a line comment")
        self.edit("demo.c", "#define N 3 /" "* three */", "// three\n#define N 3")
        self.edit("demo.c", "} // beside", "}")
        self.edit("tool.py", "return 2 * x  # beside", "# above\n    return 2 * x")
        self.edit("run.sh", "# what it does", "# what it does, reworded\n\n# and more")
        self.edit("Makefile", "# a makefile", "# the makefile")
        self.edit("notes.md", "# notes", "# other notes")
        self.assertEqual(self.found(), [])

    def test_docstring_change_passes(self):
        self.edit("tool.py", '\"\"\"Doubles x.\"\"\"', '\"\"\"Returns twice x.\"\"\"')
        self.edit("tool.py", '\"\"\"Module docstring.\"\"\"\n', "# Module comment.\n")
        self.assertEqual(self.found(), [])

    def test_docstring_only_body_may_become_pass(self):
        self.write("err.py", 'class E(Exception):\n    \"\"\"A problem.\"\"\"\n')
        self.git("add", "err.py")
        self.git("commit", "-q", "-m", "err")
        self.base = self.git("rev-parse", "HEAD").strip()
        self.write("err.py", "# A problem.\nclass E(Exception):\n    pass\n")
        self.assertEqual(self.found(), [])
        self.write("err.py", "class E(Exception):\n    x = 1\n")
        self.assertEqual(self.found(), ["err.py"])

    def test_one_character_code_changes_fail(self):
        cases = [("demo.c", "2 * x", "3 * x"), ("demo.c", '"a  /' '* kept */  b"', '"a /' '* kept */  b"'),
                 ("tool.py", "2 * x", "3 * x"), ("run.sh", "echo hi", "echo ho"),
                 ("Makefile", "@echo done", "@echo dune"), ("a.conf", "key = 1", "key = 2"),
                 ("data.csv", "1,2", "1,3")]
        for name, old, new in cases:
            with self.subTest(name=name, old=old):
                self.edit(name, old, new)
                self.assertEqual(self.found(), [name])
                self.edit(name, new, old)

    def test_trailing_shell_comment_counts(self):
        self.edit("run.sh", "# trailing", "# changed")
        self.edit("a.conf", "# why", "# because")
        self.assertEqual(self.found(), ["a.conf", "run.sh"])

    def test_added_and_removed_files_fail_except_md(self):
        os.remove(os.path.join(self.repo, "notes.md"))
        self.write("README_info.md", "new\n")
        self.assertEqual(self.found(), [])
        os.remove(os.path.join(self.repo, "data.csv"))
        self.write("new.c", "int x;\n")
        self.assertEqual(self.found(), ["data.csv", "new.c"])

    def run_main(self, base):
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            rc = code_unchanged.main(["--base", base, "--repo", self.repo])
        return rc, out.getvalue()

    def test_main_exit_codes(self):
        self.assertEqual(self.run_main(self.base)[0], 0)
        self.edit("demo.c", "2 * x", "3 * x")
        rc, out = self.run_main(self.base)
        self.assertEqual(rc, 1)
        self.assertIn("demo.c: c code differs", out)
        rc, out = self.run_main("no-such")
        self.assertEqual(rc, 2)
        self.assertIn("not a commit", out)


if __name__ == "__main__":
    unittest.main()
