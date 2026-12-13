# Tests for tools/check_results.py: each failing case breaks one thing in a good fixture CSV.
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
# noqa: E402
import check_results as cr

REPO = Path(__file__).resolve().parent.parent
FIXTURES = REPO / "tests" / "fixtures" / "results"
SCRIPT = REPO / "tools" / "check_results.py"


def good_text(fmt="focusd-sweep"):
    return (FIXTURES / f"{fmt}.csv").read_text(encoding="utf-8")


# Insert rows (a string of whole lines) just before the closing '# pings:' line.
def add_rows(text, rows):
    head, sep, closing = text.rstrip("\n").rpartition("\n")
    assert closing.startswith("# pings: "), closing
    return head + sep + rows.rstrip("\n") + "\n" + closing + "\n"


# Files written before a column was added (cr.OLDER_COLUMNS) still pass, in exactly their
# older layout. tests/fixtures/results-older/ holds such files, committed before the change.
class OlderColumns(unittest.TestCase):

    OLDER = REPO / "tests" / "fixtures" / "results-older"

    @classmethod
    def setUpClass(cls):
        cls.formats = cr.load_formats()

    def problems(self, text):
        return [msg for _, msg in cr.check_text(text, self.formats)[1]]

    def test_older_scand_tile_is_the_list_before_task_24(self):
        new = self.formats["scand-tile"]
        self.assertEqual(new[-1], "centre_offset_um")
        self.assertEqual(cr.OLDER_COLUMNS["scand-tile"], [new[:-1]])

    def test_committed_older_files_pass(self):
        files = sorted(self.OLDER.glob("*.csv"))
        self.assertEqual([f.name for f in files], ["scand-tile.csv"])
        for path in files:
            with self.subTest(path=path.name):
                self.assertEqual(self.problems(path.read_text()), [])
        n, _, problems = cr.check_folder(self.OLDER, self.formats)
        self.assertEqual((n, problems), (1, []))

    def test_older_layout_changed_still_fails(self):
        text = (self.OLDER / "scand-tile.csv").read_text()
        old = ",".join(cr.OLDER_COLUMNS["scand-tile"][0])
        cols = cr.OLDER_COLUMNS["scand-tile"][0]
        swapped = ",".join([cols[1], cols[0]] + cols[2:])
        # Rejected, measured against the doc's (new) list.
        self.assertIn("column line does not match format 'scand-tile'",
                      " ".join(self.problems(text.replace(old, swapped, 1))))
        short = ",".join(cols[:-1])
        self.assertIn("missing pings", " ".join(self.problems(text.replace(old, short, 1))))

    def test_older_layout_is_only_for_its_own_format(self):
        text = good_text("focusd-sweep")
        header = ",".join(self.formats["focusd-sweep"])
        older = ",".join(cr.OLDER_COLUMNS["scand-tile"][0])
        self.assertTrue(self.problems(text.replace(header, older, 1)))

    def test_new_and_older_side_by_side(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "new").mkdir()
            (Path(d) / "new" / "scand-tile.csv").write_text(good_text("scand-tile"))
            (Path(d) / "old").mkdir()
            (Path(d) / "old" / "scand-tile.csv").write_text(
                (self.OLDER / "scand-tile.csv").read_text())
            n, _, problems = cr.check_folder(Path(d), self.formats)
            self.assertEqual((n, problems), (2, []))


class LoadFormats(unittest.TestCase):
    def test_doc_formats(self):
        formats = cr.load_formats()
        self.assertEqual(sorted(formats), sorted([
            "focusd-frame", "focusd-sweep", "scand-tile", "fault-log", "camd-frame",
            "staged-move", "inspectd-burst", "bench-request", "m6-qnx-time"]))
        self.assertEqual(formats["fault-log"],
                         ["t_ns", "process", "event", "scan_pos", "detail", "value"])
        # The fault-log events table comes after the column table and is not read as columns.
        self.assertNotIn("camd", formats["fault-log"])

    def test_bad_doc(self):
        with tempfile.TemporaryDirectory() as d:
            doc = Path(d) / "doc.md"
            doc.write_text("# nothing here\n")
            with self.assertRaises(cr.DocError):
                cr.load_formats(doc)
            doc.write_text("### Format `a`\n\n| Column |\n| --- |\n| `x` |\n| `x` |\n")
            with self.assertRaises(cr.DocError):
                cr.load_formats(doc)
            doc.write_text("### Format `a`\n\nno table\n")
            with self.assertRaises(cr.DocError):
                cr.load_formats(doc)
            with self.assertRaises(cr.DocError):
                cr.load_formats(Path(d) / "missing.md")


class CheckText(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.formats = cr.load_formats()

    def problems(self, text):
        return [msg for _, msg in cr.check_text(text, self.formats)[1]]

    def assertRejected(self, text, expect):
        msgs = self.problems(text)
        self.assertTrue(msgs, "expected a problem, got none")
        self.assertTrue(any(expect in m for m in msgs), f"{expect!r} not in {msgs}")

    def test_good_fixtures(self):
        for path in sorted(FIXTURES.glob("*.csv")):
            with self.subTest(path=path.name):
                self.assertEqual(self.problems(path.read_text()), [])

    # Dropping any one stamp line is rejected, naming that line.
    def test_each_stamp_line_missing(self):
        text = good_text()
        lines = text.split("\n")
        for n, field in enumerate(cr.STAMP_FIELDS):
            with self.subTest(field=field):
                self.assertTrue(lines[n].startswith(f"# {field}: "))
                broken = "\n".join(lines[:n] + lines[n + 1:])
                self.assertRejected(broken, f"missing stamp line '# {field}:'")

    def test_each_stamp_line_empty(self):
        lines = good_text().split("\n")
        for n, field in enumerate(cr.STAMP_FIELDS):
            with self.subTest(field=field):
                broken = lines[:n] + [f"# {field}: "] + lines[n + 1:]
                self.assertTrue(self.problems("\n".join(broken)))

    def test_config_line_missing(self):
        lines = good_text().split("\n")
        first = next(i for i, l in enumerate(lines) if l.startswith("# config: "))
        broken = "\n".join(lines[:first] + lines[first + 1:])
        self.assertRejected(broken, "'# config:' lines, but config_lines says")

    def test_config_line_extra(self):
        lines = good_text().split("\n")
        first = next(i for i, l in enumerate(lines) if l.startswith("# config: "))
        broken = "\n".join(lines[:first] + ["# config:"] + lines[first:])
        self.assertRejected(broken, "'# config:' lines, but config_lines says")

    # Dropping any one column from the column line is rejected, naming that column.
    def test_each_column_missing(self):
        for fmt, cols in self.formats.items():
            text = good_text(fmt)
            header = ",".join(cols)
            for col in cols:
                if [c for c in cols if c != col] in cr.OLDER_COLUMNS.get(fmt, []):
                    # an older layout, accepted (OlderColumns below)
                    continue
                with self.subTest(fmt=fmt, col=col):
                    short = ",".join(c for c in cols if c != col)
                    broken = text.replace(header + "\n", short + "\n", 1)
                    self.assertNotEqual(broken, text)
                    self.assertRejected(broken, f"missing {col}")

    def test_column_extra_and_order(self):
        cols = self.formats["staged-move"]
        text = good_text("staged-move")
        header = ",".join(cols)
        self.assertRejected(text.replace(header, header + ",extra", 1), "not in the doc: extra")
        swapped = ",".join([cols[1], cols[0]] + cols[2:])
        self.assertRejected(text.replace(header, swapped, 1), "wrong order")

    def test_no_column_line(self):
        lines = good_text().split("\n")
        header = next(i for i, l in enumerate(lines) if not l.startswith("#"))
        self.assertRejected("\n".join(lines[:header]) + "\n", "no column line")

    def test_row_width(self):
        text = good_text("inspectd-burst")
        self.assertEqual(self.problems(add_rows(text, "4,5,6\n")), [])
        self.assertRejected(add_rows(text, "1,2\n"), "row has 2 fields, the column line has 3")
        self.assertRejected(add_rows(text, "1,2,3,4\n"), "row has 4 fields")
        self.assertRejected(add_rows(text, "\n"), "row has 1 fields")

    def test_closing_line(self):
        text = good_text()
        self.assertTrue(text.endswith("\n# pings: 3\n"))
        # Missing.
        no_close = text[: -len("# pings: 3\n")]
        self.assertRejected(no_close, "missing closing stamp line '# pings:'")
        # Not last: a row after it.
        self.assertRejected(text + "1,2\n", "missing closing stamp line '# pings:'")
        # Bad values.
        for bad in ("-1", "x", "", "3.5", "+3"):
            with self.subTest(value=bad):
                self.assertRejected(no_close + f"# pings: {bad}\n", "pings")
        # "none" only for the benchmark.
        self.assertRejected(no_close + "# pings: none\n",
                            "'# pings: none' is only allowed in format 'bench-request'")
        bench = good_text("bench-request")
        self.assertTrue(bench.endswith("\n# pings: none\n"))
        self.assertEqual(self.problems(bench), [])
        self.assertEqual(self.problems(bench.replace("# pings: none", "# pings: 0")), [])
        # No rows at all is fine: stamp, column line, closing line.
        lines = text.split("\n")
        header = next(i for i, l in enumerate(lines) if not l.startswith("#"))
        self.assertEqual(self.problems("\n".join(lines[: header + 1]) + "\n# pings: 0\n"), [])

    def test_comment_among_rows(self):
        self.assertRejected(add_rows(good_text(), "# pings: 2\n"), "comment line among the rows")

    def replace_stamp(self, field, value, fmt="focusd-sweep"):
        lines = good_text(fmt).split("\n")
        n = cr.STAMP_FIELDS.index(field)
        lines[n] = f"# {field}: {value}"
        return "\n".join(lines)

    def test_stamp_values(self):
        cases = [
            ("stamp", "2", "stamp version"),
            ("format", "no-such-format", "unknown format 'no-such-format'"),
            ("git_commit", "0123456789ABCDEF0123456789abcdef01234567", "git_commit"),
            ("git_commit", "0123456789abcdef0123456789abcdef01234567-dirty", "git_commit"),
            ("git_commit", "abc", "git_commit"),
            ("seed", "1003", "seed 1003 is not run.base_seed + run.repeat"),
            ("seed", "x", "seed 'x'"),
            ("kvm", "yes", "kvm 'yes'"),
            ("vcpus", "0", "vcpus '0'"),
            ("guest_ram_mb", "-1", "guest_ram_mb '-1'"),
            ("config_lines", "x", "config_lines 'x'"),
        ]
        for field, value, expect in cases:
            with self.subTest(field=field, value=value):
                self.assertRejected(self.replace_stamp(field, value), expect)

    # A file stamped as one format but carrying another format's columns.
    def test_format_of_another_file(self):
        self.assertRejected(self.replace_stamp("format", "fault-log"),
                            "column line does not match format 'fault-log'")

    # m6_time's format: a good file with real-looking rows passes; columns or rows off fail.
    def test_m6_qnx_time(self):
        text = add_rows(good_text("m6-qnx-time"), "brenner,0,2071233\nnormvar,999,1104370\n")
        self.assertEqual(self.problems(text), [])
        self.assertRejected(text.replace("metric,frame,ns", "metric,slot,ns"),
                            "missing frame; not in the doc: slot")
        self.assertRejected(text.replace("metric,frame,ns", "metric,ns,frame"),
                            "columns in the wrong order")
        self.assertRejected(add_rows(text, "brenner,1,2,3\n"), "row has 4 fields")
        self.assertRejected(text.replace("# pings: 3", "# pings: none"),
                            "only allowed in format 'bench-request'")

    def replace_config(self, old, new):
        text = good_text()
        self.assertIn(old, text)
        return text.replace(old, new, 1)

    def test_config_content(self):
        self.assertRejected(self.replace_config("# config: run.base_seed = 1000",
                                                "# config: base_seed = 1000"),
                            "is not 'process.key = value'")
        self.assertRejected(self.replace_config("# config: run.base_seed = 1000",
                                                "# config: # run.base_seed = 1000"),
                            "config has no 'run.base_seed'")
        self.assertRejected(self.replace_config("# config: run.repeat    = 2",
                                                "# config: run.repeats   = 2"),
                            "config has no 'run.repeat'")
        self.assertRejected(self.replace_config("# config: camd.inheritance = off",
                                                "# config: cmad.inheritance = off"),
                            "unknown process")
        self.assertRejected(self.replace_config("# config: camd.inheritance = off",
                                                "# config: run.repeat = 2"),
                            "'run.repeat' set twice")
        self.assertRejected(self.replace_config("# config: run.base_seed = 1000",
                                                "# config: run.base_seed = 0"),
                            "run.base_seed '0'")

    def test_empty_file(self):
        self.assertRejected("", "missing stamp line '# stamp:' (found end of file)")


class Folder(unittest.TestCase):
    def run_script(self, *args):
        return subprocess.run([sys.executable, str(SCRIPT), *args], capture_output=True,
                              text=True)

    def test_fixtures_pass(self):
        r = self.run_script("--every-format", str(FIXTURES))
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("9 CSV files checked", r.stdout)
        self.assertIn(", 0 problems", r.stdout)

    def test_bad_file_in_subfolder_fails(self):
        with tempfile.TemporaryDirectory() as d:
            sub = Path(d) / "m3" / "repeat1"
            sub.mkdir(parents=True)
            (sub / "good.csv").write_text(good_text())
            (sub / "notes.txt").write_text("not a CSV, ignored\n")
            r = self.run_script(d)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            lines = good_text().split("\n")
            (sub / "bad.csv").write_text("\n".join(lines[:3] + lines[4:]))
            r = self.run_script(d)
            self.assertEqual(r.returncode, 1)
            self.assertIn("bad.csv:4: missing stamp line '# git_commit:'", r.stdout)

    def test_every_format(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "one.csv").write_text(good_text())
            self.assertEqual(self.run_script(d).returncode, 0)
            r = self.run_script("--every-format", d)
            self.assertEqual(r.returncode, 1)
            self.assertIn("no CSV of format 'fault-log'", r.stdout)

    def test_missing_folder(self):
        r = self.run_script(str(REPO / "no-such-folder"))
        self.assertEqual(r.returncode, 2)
        self.assertIn("does not exist", r.stderr)

    def test_unreadable_bytes(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "bin.csv").write_bytes(b"\xff\xfe\x00")
            r = self.run_script(d)
            self.assertEqual(r.returncode, 1)
            self.assertIn("cannot read", r.stdout)


if __name__ == "__main__":
    unittest.main()


HEX = "0123456789abcdef0123456789abcdef01234567"
UNSTAMPED = f"# written by some host tool\n# git_commit: {HEX}\na,b\n1,2\n"


class Exempt(unittest.TestCase):
    def run_script(self, *args):
        return subprocess.run([sys.executable, str(SCRIPT), *args], capture_output=True,
                              text=True)

    def test_list_is_short_and_named(self):
        self.assertIn("neighbour_check.csv", cr.EXEMPT)
        self.assertIn("m1-metrics.csv", cr.EXEMPT)
        for name, writer in cr.EXEMPT.items():
            self.assertTrue(name.endswith(".csv"))
            # each entry names the program that writes it: a host tool or a host test program
            self.assertRegex(writer, r"(^|\s)(tools|tests)/\S+\.(py|c)\b")

    def test_exempt_file_passes(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "neighbour_check.csv").write_text(UNSTAMPED)
            r = self.run_script(d)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("1 CSV files checked", r.stdout)
            self.assertIn("(1 exempt), 0 problems", r.stdout)

    def test_unstamped_file_not_on_list_fails(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "neighbour_check.csv").write_text(UNSTAMPED)
            (Path(d) / "other_check.csv").write_text(UNSTAMPED)
            r = self.run_script(d)
            self.assertEqual(r.returncode, 1)
            self.assertIn("other_check.csv:1: missing stamp line '# stamp:'", r.stdout)
            self.assertNotIn("neighbour_check.csv", r.stdout.replace("other_check", ""))

    def test_same_name_in_subfolder_not_exempt(self):
        with tempfile.TemporaryDirectory() as d:
            sub = Path(d) / "m3"
            sub.mkdir()
            (sub / "neighbour_check.csv").write_text(UNSTAMPED)
            r = self.run_script(d)
            self.assertEqual(r.returncode, 1)
            self.assertIn("missing stamp line '# stamp:'", r.stdout)

    def test_exempt_file_needs_git_commit(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "neighbour_check.csv").write_text("# host tool\na,b\n1,2\n")
            r = self.run_script(d)
            self.assertEqual(r.returncode, 1)
            self.assertIn("exempt file has no '# git_commit: <40 hex>' line", r.stdout)
            # A git_commit line after the header does not count.
            (Path(d) / "neighbour_check.csv").write_text(f"a,b\n# git_commit: {HEX}\n")
            self.assertEqual(self.run_script(d).returncode, 1)

    # The neighbour check's own committed CSV satisfies the exempt-file rule.
    def test_repo_neighbour_check_header(self):
        path = REPO / "results" / "neighbour_check.csv"
        if not path.exists():
            self.skipTest("results/neighbour_check.csv not in this checkout")
        self.assertEqual(cr.check_exempt(path.read_text(encoding="utf-8")), [])

    # Measurement 1's committed CSV satisfies the exempt-file rule.
    def test_repo_m1_metrics_header(self):
        path = REPO / "results" / "m1-metrics.csv"
        if not path.exists():
            self.skipTest("results/m1-metrics.csv not in this checkout")
        self.assertEqual(cr.check_exempt(path.read_text(encoding="utf-8")), [])

    def test_exempt_names_in_doc(self):
        doc = (REPO / "docs" / "results-format.md").read_text(encoding="utf-8")
        for name in cr.EXEMPT:
            self.assertIn(f"`{name}`", doc)


# The process names live in three places; they must be the same list.
class ProcessNames(unittest.TestCase):

    def c_names(self):
        src = (REPO / "lib" / "config" / "config.c").read_text(encoding="utf-8")
        m = re.search(r"config_processes\[\]\s*=\s*\{(.*?)\};", src, re.S)
        self.assertIsNotNone(m, "config_processes[] not found in lib/config/config.c")
        names = re.findall(r'"([^"]*)"', m.group(1))
        self.assertIn("NULL", m.group(1))
        return names

    def doc_names(self):
        doc = (REPO / "docs" / "results-format.md").read_text(encoding="utf-8")
        m = re.search(r"is one of the known prefixes:(.*?)\. Any other prefix", doc, re.S)
        self.assertIsNotNone(m, "the 'known prefixes' rule not found in docs/results-format.md")
        return re.findall(r"`([^`]*)`", m.group(1))

    def test_same_names_everywhere(self):
        c = self.c_names()
        doc = self.doc_names()
        py = cr.PROCESSES
        self.assertEqual(len(c), len(set(c)), "a name is listed twice in lib/config")
        self.assertEqual(len(doc), len(set(doc)), "a name is listed twice in the doc")
        self.assertEqual(set(c), set(doc), "lib/config and docs/results-format.md differ")
        self.assertEqual(set(c), set(py), "lib/config and tools/check_results.py differ")
        self.assertIn("run", c)
