#!/usr/bin/env python3
"""Check that every CSV under a folder has a complete stamp and the right columns.

Usage:
    python3 tools/check_results.py FOLDER [--every-format]
    make check-results RESULTS=FOLDER          (FOLDER defaults to results)

The rules are in docs/results-format.md ("What tools/check_results.py checks"). The column
lists are read from that file's "### Format `name`" tables, so the doc is the only place
they are written down. A format may also accept an older column line, exactly as it was before
a column was added (OLDER_COLUMNS below), so files written before the change still pass.

--every-format also requires at least one CSV of every format in the doc; `make test` uses it
on the CSVs that tests/test_stamp.c writes with lib/stamp, so a format missing on either side
is caught.

Prints one line per problem and exits 1 if there is any, 2 if the folder or the doc cannot be
read, 0 otherwise.
"""
import argparse
import re
import sys
from pathlib import Path

DESCRIPTION = 'Check that every CSV under a folder has a complete stamp and the right columns.'

REPO = Path(__file__).resolve().parent.parent
DOC = REPO / "docs" / "results-format.md"

# The stamp lines, in order (docs/results-format.md, "The stamp"); then the "# config:" lines.
STAMP_FIELDS = [
    "stamp", "format", "writer", "git_commit", "config_file", "seed", "qemu_version",
    "qemu_args", "host_cpu", "kvm", "vcpus", "guest_ram_mb", "config_lines",
]

# Host-analysis CSVs that are not in any format of docs/results-format.md: they are written on
# the host by their own tool, with that tool's own header. Each is named by its path relative to
# the folder being checked (so the same name in a subfolder is not exempt), with the tool that
# writes it. An exempt file is not checked against a format, but its leading '#' lines must still
# hold "# git_commit: <40 lower-case hex characters>", so it still says which code made it.
EXEMPT = {
    "neighbour_check.csv": "tools/neighbour_check.py (task 03, the neighbour check)",
    "m1-metrics.csv": "tests/test_focus.c via make m1 (task 06, measurement 1)",
    # Measurement 6, offline half: host results with no QEMU facts to stamp (task 19;
    # docs/notes/decisions.md, "Reference focus for the analysis").
    "m6-offline.csv": "tools/m6_offline.py via make m6-results (task 19, measurement 6)",
    "m6-guard.csv": "tools/m6_offline.py via make m6-results (task 19, measurement 6)",
    "m6-fit.csv": "tools/m6_offline.py via make m6-results (task 19, measurement 6)",
    "reference-focus.csv": "tools/m6_offline.py via make m6-results (task 19, measurement 6)",
}

# Older column lines still accepted, by format: files written before a column was added to the
# doc's table. Each entry is the whole column line as it was, so only that exact older layout
# passes; any other difference from the doc's table still fails.
OLDER_COLUMNS = {
    # Before task 24 added centre_offset_um (docs/notes/decisions.md, "Drift tracking (m24)").
    "scand-tile": [["scan_pos", "tile", "attempt", "reason", "sweep_id", "t_start_ns",
                    "t_end_ns", "status", "peak_z_um", "tile_result", "pings"]],
}

# The process names a config key may start with; the same list as lib/config/config.c.
PROCESSES = {
    "run", "staged", "camd", "focusd", "scand", "superd", "inspectd", "httpd", "csctl", "bench",
}

FORMAT_HEADING = re.compile(r"^###\s+Format\s+`([a-z0-9-]+)`\s*$")
COLUMN_CELL = re.compile(r"^\|\s*`([a-z0-9_]+)`\s*\|")
CONFIG_LINE = re.compile(r"^([a-z][a-z0-9_]*)\.([a-z][a-z0-9_]*)\s*=\s*(\S.*)$")
COMMIT = re.compile(r"^[0-9a-f]{40}$")
POSITIVE_INT = re.compile(r"^[0-9]{1,9}$")
WHOLE = re.compile(r"^-?[0-9]+$")
COUNT = re.compile(r"^[0-9]+$")

# The closing stamp line, last in every file: superd's ping count when the file was written.
CLOSING = "# pings: "
PINGS_NONE_FORMAT = "bench-request"   # the only format that may close with "# pings: none"


class DocError(Exception):
    """docs/results-format.md could not be read or has no usable format tables."""


def load_formats(doc_path=DOC):
    """Return {format name: [column names]} from the doc's "### Format `name`" tables.

    Only the first table after each heading is read, and only rows whose first cell is a name
    in backticks (so the header and separator rows are skipped).
    """
    try:
        lines = Path(doc_path).read_text(encoding="utf-8").splitlines()
    except OSError as e:
        raise DocError(f"{doc_path}: {e}") from e
    formats = {}
    current = None       # format whose table we are looking for or reading
    in_table = False
    in_code = False      # inside a ``` block, where '#' lines are not headings
    for line in lines:
        if line.startswith("```"):
            in_code = not in_code
            continue
        if in_code:
            continue
        m = FORMAT_HEADING.match(line)
        if m:
            current = m.group(1)
            if current in formats:
                raise DocError(f"{doc_path}: format '{current}' is listed twice")
            formats[current] = []
            in_table = False
            continue
        if line.startswith("#"):
            current = None   # any other heading ends the format's section
            continue
        if current is None:
            continue
        if line.startswith("|"):
            in_table = True
            c = COLUMN_CELL.match(line)
            if c:
                formats[current].append(c.group(1))
        elif in_table:
            current = None   # the first table has ended
            in_table = False
    if not formats:
        raise DocError(f"{doc_path}: no '### Format' tables found")
    for name, cols in formats.items():
        if not cols:
            raise DocError(f"{doc_path}: format '{name}' has no columns")
        if len(set(cols)) != len(cols):
            raise DocError(f"{doc_path}: format '{name}' lists a column twice")
    return formats


def check_config(config_lines, stamp, problems):
    """Check the "# config:" lines' content and that the seed is base seed + repeat."""
    seen = {}
    for n, text in config_lines:
        body = text.split("#", 1)[0].strip()
        if not body:
            continue
        m = CONFIG_LINE.match(body)
        if not m:
            problems.append((n, f"config line is not 'process.key = value': {text!r}"))
            continue
        process, key, value = m.group(1), m.group(2), m.group(3)
        full = f"{process}.{key}"
        if process not in PROCESSES:
            problems.append((n, f"config key '{full}' has an unknown process"))
        if full in seen:
            problems.append((n, f"config key '{full}' set twice"))
        seen[full] = value.strip()
    base = seen.get("run.base_seed")
    repeat = seen.get("run.repeat")
    if base is None or repeat is None:
        missing = "run.base_seed" if base is None else "run.repeat"
        problems.append((None, f"config has no '{missing}'"))
        return
    if not WHOLE.match(base) or int(base) < 1:
        problems.append((None, f"run.base_seed '{base}' is not a whole number of 1 or more"))
        return
    if not WHOLE.match(repeat) or int(repeat) < 0:
        problems.append((None, f"run.repeat '{repeat}' is not a whole number of 0 or more"))
        return
    if stamp["seed"] != str(int(base) + int(repeat)):
        problems.append((None, f"seed {stamp['seed']} is not run.base_seed + run.repeat "
                               f"({base} + {repeat})"))


def check_text(text, formats):
    """Check one CSV's text. Returns (format name or None, [(line number or None, message)])."""
    problems = []
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines.pop()                  # the final newline does not start another line
    i = 0

    # 1. The stamp lines, in order, each non-empty.
    stamp = {}
    for field in STAMP_FIELDS:
        prefix = f"# {field}: "
        if i >= len(lines) or not lines[i].startswith(prefix):
            found = repr(lines[i]) if i < len(lines) else "end of file"
            problems.append((i + 1, f"missing stamp line '# {field}:' (found {found})"))
            return stamp.get("format"), problems
        value = lines[i][len(prefix):]
        if value.strip() == "":
            problems.append((i + 1, f"stamp line '# {field}:' is empty"))
        stamp[field] = value
        i += 1

    # 2. The stamp values.
    fmt = stamp["format"]
    if stamp["stamp"] != "1":
        problems.append((1, f"stamp version '{stamp['stamp']}' is not 1"))
    if fmt not in formats:
        problems.append((2, f"unknown format '{fmt}'"))
    if not COMMIT.match(stamp["git_commit"]):
        problems.append((4, f"git_commit '{stamp['git_commit']}' is not 40 lower-case hex "
                            "characters"))
    if not WHOLE.match(stamp["seed"]):
        problems.append((6, f"seed '{stamp['seed']}' is not a whole number"))
    if stamp["kvm"] not in ("on", "off"):
        problems.append((10, f"kvm '{stamp['kvm']}' is not on or off"))
    for field, n in (("vcpus", 11), ("guest_ram_mb", 12)):
        v = stamp[field]
        if not POSITIVE_INT.match(v) or int(v) == 0:
            problems.append((n, f"{field} '{v}' is not a whole number above 0"))
    if not WHOLE.match(stamp["config_lines"]) or int(stamp["config_lines"]) < 0:
        problems.append((13, f"config_lines '{stamp['config_lines']}' is not a whole number"))
        return fmt, problems

    # 3. Exactly config_lines "# config:" lines.
    want = int(stamp["config_lines"])
    config_lines = []
    while i < len(lines) and (lines[i] == "# config:" or lines[i].startswith("# config: ")):
        config_lines.append((i + 1, lines[i][len("# config: "):]))
        i += 1
    if len(config_lines) != want:
        problems.append((i + 1, f"{len(config_lines)} '# config:' lines, but config_lines "
                                f"says {want}"))
    if WHOLE.match(stamp["seed"]):
        check_config(config_lines, stamp, problems)

    # 4. The column line.
    if i >= len(lines):
        problems.append((i + 1, "no column line"))
        return fmt, problems
    if lines[i].startswith("#"):
        problems.append((i + 1, f"unexpected comment line where the column line should be: "
                                f"{lines[i]!r}"))
        return fmt, problems
    got = lines[i].split(",")
    if fmt in formats:
        cols = formats[fmt]
        if got != cols and got in OLDER_COLUMNS.get(fmt, []):
            pass   # a file written before a column was added: accepted as it is
        elif got != cols:
            missing = [c for c in cols if c not in got]
            extra = [c for c in got if c not in cols]
            detail = []
            if missing:
                detail.append("missing " + ", ".join(missing))
            if extra:
                detail.append("not in the doc: " + ", ".join(extra))
            if not detail:
                detail.append("columns in the wrong order")
            problems.append((i + 1, f"column line does not match format '{fmt}': "
                                    + "; ".join(detail)))
    ncols = len(got)
    i += 1

    # 5. The closing stamp line "# pings: <count>", last in the file.
    last = len(lines) - 1
    rows_end = len(lines)
    if last < i or not lines[last].startswith(CLOSING):
        problems.append((len(lines) + 1, f"missing closing stamp line '{CLOSING.strip()}' "
                                         "at the end of the file"))
    else:
        rows_end = last
        value = lines[last][len(CLOSING):]
        if value == "none":
            if fmt != PINGS_NONE_FORMAT:
                problems.append((last + 1, f"'{CLOSING}none' is only allowed in format "
                                           f"'{PINGS_NONE_FORMAT}'"))
        elif not COUNT.match(value):
            problems.append((last + 1, f"pings '{value}' is not a whole number of 0 or more"))

    # 6. Rows: no comment lines, each as wide as the column line.
    for n in range(i, rows_end):
        if lines[n].startswith("#"):
            problems.append((n + 1, f"comment line among the rows: {lines[n]!r}"))
            continue
        width = lines[n].count(",") + 1
        if width != ncols:
            problems.append((n + 1, f"row has {width} fields, the column line has {ncols}"))
    return fmt, problems


def check_exempt(text):
    """An exempt file's only check: a "# git_commit:" line among its leading '#' lines."""
    for line in text.split("\n"):
        if not line.startswith("#"):
            break
        if line.startswith("# git_commit: ") and COMMIT.match(line[len("# git_commit: "):]):
            return []
    return [(None, "exempt file has no '# git_commit: <40 hex>' line in its header")]


def check_folder(folder, formats, every_format=False):
    """Check every .csv under folder.

    Returns (number of files, number of them exempt, [problem lines]).
    """
    out = []
    seen_formats = set()
    exempt = 0
    files = sorted(p for p in Path(folder).rglob("*.csv") if p.is_file())
    for path in files:
        try:
            text = path.read_text(encoding="utf-8")
        except (OSError, UnicodeDecodeError) as e:
            out.append(f"{path}: cannot read: {e}")
            continue
        if path.relative_to(folder).as_posix() in EXEMPT:
            exempt += 1
            for _, msg in check_exempt(text):
                out.append(f"{path}: {msg}")
            continue
        fmt, problems = check_text(text, formats)
        if fmt is not None:
            seen_formats.add(fmt)
        for n, msg in problems:
            out.append(f"{path}:{n}: {msg}" if n is not None else f"{path}: {msg}")
    if every_format:
        for name in formats:
            if name not in seen_formats:
                out.append(f"{folder}: no CSV of format '{name}'")
    return len(files), exempt, out


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    ap.add_argument("folder")
    ap.add_argument("--every-format", action="store_true",
                    help="also require at least one CSV of every format in the doc")
    ap.add_argument("--doc", default=str(DOC), help=argparse.SUPPRESS)
    args = ap.parse_args(argv)

    if not Path(args.folder).is_dir():
        print(f"check_results: folder '{args.folder}' does not exist", file=sys.stderr)
        return 2
    try:
        formats = load_formats(args.doc)
    except DocError as e:
        print(f"check_results: {e}", file=sys.stderr)
        return 2
    n, exempt, problems = check_folder(args.folder, formats, args.every_format)
    for p in problems:
        print(p)
    print(f"check_results: {n} CSV files checked in {args.folder} ({exempt} exempt), "
          f"{len(problems)} problems")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
