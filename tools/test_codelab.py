#!/usr/bin/env python3
# Tests for codelab/README.md: its make commands, cited lines, links and wording, against the repo.
import re
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
CODELAB = REPO / "codelab"
README = CODELAB / "README.md"
# A citation is `path:first-last` on its own line, then a blank line and a C block holding exactly
# those lines of that file.
CITATION = re.compile(r"^`([\w./-]+):(\d+)-(\d+)`$", re.M)
EXCERPT = re.compile(r"^`([\w./-]+):(\d+)-(\d+)`\n\n```c\n(.*?)\n```$", re.M | re.S)
# A number with a time unit: a measured value, which the codelab describes only in words.
TIMED_NUMBER = re.compile(r"\d+(\.\d+)?\s*(ns|us|µs|ms|s)\b")
# Each step's program may be at most this many lines long.
MAX_PROGRAM_LINES = 150


# Every target a rule in the Makefile names at the start of a line (not := or ?= assignments).
def make_targets():
    targets = set()
    for line in (REPO / "Makefile").read_text().splitlines():
        m = re.match(r"^([A-Za-z0-9_.%$()/-][^:=#]*?)\s*:(?![=:])", line)
        if m:
            targets.update(m.group(1).split())
    return targets


# text -> (prose with every fenced block removed, the list of (language, body) blocks).
def split_blocks(text):
    blocks = re.findall(r"^```(\w*)\n(.*?)^```$", text, re.M | re.S)
    prose = re.sub(r"^```\w*\n.*?^```$", "", text, flags=re.M | re.S)
    return prose, blocks


# A heading's anchor as GitHub makes it: lower case, punctuation dropped, spaces to hyphens.
def anchor(heading):
    return re.sub(r"[^\w\- ]", "", heading.strip().lower()).replace(" ", "-")


class CodelabReadme(unittest.TestCase):
    def setUp(self):
        self.text = README.read_text()
        self.prose, self.blocks = split_blocks(self.text)

    def test_every_command_is_a_real_make_target(self):
        targets = make_targets()
        commands = []
        for lang, body in self.blocks:
            if lang == "bash":
                commands += [ln.split("#")[0].strip() for ln in body.splitlines() if ln.strip()]
        commands += re.findall(r"`(make [^`]+)`", self.prose)
        self.assertGreater(len(commands), 0)
        for cmd in commands:
            words = cmd.split()
            self.assertEqual(words[0], "make", f"not a make command: {cmd}")
            names = [w for w in words[1:] if "=" not in w]
            self.assertEqual(len(names), 1, f"one target expected: {cmd}")
            self.assertIn(names[0], targets, f"no such make target: {cmd}")
            step = [w for w in words[1:] if w.startswith("N=")]
            if names[0] == "codelab-step":
                self.assertEqual(len(step), 1, f"codelab-step needs N=: {cmd}")
                self.assertIn(step[0][2:], "12345", f"steps are 1 to 5: {cmd}")

    def test_every_step_is_run(self):
        for n in "12345":
            self.assertTrue(f"make codelab-step N={n}\n" in self.text, f"step {n} is never run")

    def test_every_citation_is_followed_by_exactly_those_lines(self):
        cited = CITATION.findall(self.text)
        excerpts = EXCERPT.findall(self.text)
        self.assertGreater(len(cited), 0)
        self.assertEqual(len(cited), len(excerpts), "a citation without its excerpt")
        for path, first, last, body in excerpts:
            first, last = int(first), int(last)
            f = REPO / path
            self.assertTrue(f.is_file(), f"cited file does not exist: {path}")
            lines = f.read_text().split("\n")
            self.assertTrue(1 <= first <= last <= len(lines),
                            f"{path}:{first}-{last} is out of range")
            self.assertEqual(body, "\n".join(lines[first - 1:last]),
                             f"{path}:{first}-{last} does not match the file")

    def test_every_link_reaches_a_file_and_heading(self):
        links = re.findall(r"\]\(([^)]+)\)", self.prose)
        self.assertGreater(len(links), 0)
        for link in links:
            self.assertFalse(link.startswith(("http:", "https:")), f"outside link: {link}")
            path, _, frag = link.partition("#")
            f = (CODELAB / path).resolve()
            self.assertTrue(f.is_file(), f"linked file does not exist: {link}")
            if frag:
                headings = re.findall(r"^#+ (.+)$", f.read_text(), re.M)
                self.assertIn(frag, [anchor(h) for h in headings], f"no such heading: {link}")

    def test_no_measured_number_is_typed_in_the_prose(self):
        found = [m.group(0) for m in TIMED_NUMBER.finditer(self.prose)]
        self.assertEqual(found, [], "describe expected results in words")


class CodelabPrograms(unittest.TestCase):
    def test_run_script_runs_only_programs_that_exist(self):
        progs = set(re.findall(r'echo "\./(\w+)', (CODELAB / "run.sh").read_text()))
        self.assertGreater(len(progs), 0)
        for p in progs:
            self.assertTrue((CODELAB / f"{p}.c").is_file(), f"run.sh runs {p}, which has no source")

    def test_programs_stay_short(self):
        for c in sorted(CODELAB.glob("*.c")):
            n = len(c.read_text().splitlines())
            self.assertLessEqual(n, MAX_PROGRAM_LINES, f"{c.name} has {n} lines")

    def test_main_readme_points_to_the_codelab_outside_the_results_block(self):
        text = (REPO / "README.md").read_text()
        outside = re.sub(r"<!-- results:start -->.*?<!-- results:end -->", "", text, flags=re.S)
        self.assertIn("(codelab/README.md)", outside)


if __name__ == "__main__":
    unittest.main()
