#!/usr/bin/env python3
"""List every config key the ClearSweep programs know, read from their own code.

Usage:
    python3 tools/config_keys.py [--out FILE] [SOURCE ...]

docs/results-format.md ("Checking the whole file before a condition runs") asks tools/run_matrix
to check every key of a config file before it starts anything, with a list of keys that "must
come from the processes' own code, so it is written in one place only". This tool is that list:
it reads the C files (default: every src/*/*.c) and collects the key named in each call to
config_get_int(), config_get_double(), config_get_bool() and config_get_str(). The key must be
a plain string literal ("process.key"); a call whose key is anything else (a variable, a
macro) is an error naming the file and line, because then this list could miss it.
run.base_seed and run.repeat are added: every process reads them through config_seed().

Output: one key per line, sorted, after a '#' header line. Written to --out (or printed).
Exit code 0, or 1 on an error (nothing is written then).
"""
import argparse
import re
import sys
from pathlib import Path

DESCRIPTION = 'List every config key the ClearSweep programs know, read from their own code.'

REPO = Path(__file__).resolve().parent.parent
ALWAYS = ["run.base_seed", "run.repeat"]   # config_seed() reads them in every process
CALL = re.compile(r"\bconfig_get_(?:int|double|bool|str)\s*\(")
# After the call's "(": the first argument (the config), a comma, then the key.
KEY_ARG = re.compile(r"[^,()]*,\s*\"([a-z][a-z0-9_]*\.[a-z][a-z0-9_]*)\"\s*,", re.S)


class KeyError_(Exception):
    """A config_get_*() call whose key cannot be read; main prints it and exits 1."""


def strip_comments(text, blank_strings=False):
    """The C text with /* */ and // comments blanked out (newlines kept, so line numbers and
    offsets stay); with blank_strings, the insides of string literals too."""
    out, i, n = [], 0, len(text)
    while i < n:
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j == -1 else j + 2
            out.append("".join(c if c == "\n" else " " for c in text[i:j]))
            i = j
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j == -1 else j
            out.append(" " * (j - i))
            i = j
        elif text[i] == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            lit = text[i:j + 1]
            if blank_strings and len(lit) >= 2:
                lit = '"' + "".join(c if c == "\n" else " " for c in lit[1:-1]) + '"'
            out.append(lit)
            i = j + 1
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def keys_in(path):
    """The keys of every config_get_*() call in one C file."""
    raw = Path(path).read_text(encoding="utf-8")
    text = strip_comments(raw)
    code = strip_comments(raw, blank_strings=True)   # a call inside a string is not a call
    keys = []
    for m in CALL.finditer(code):
        arg = KEY_ARG.match(text, m.end())
        if not arg:
            line = text.count("\n", 0, m.start()) + 1
            raise KeyError_(f"{path}:{line}: a config_get_*() call whose key is not a plain "
                            "\"process.key\" string, so it cannot be listed")
        keys.append(arg.group(1))
    return keys


def collect(sources):
    keys = set(ALWAYS)
    for src in sources:
        keys.update(keys_in(src))
    return sorted(keys)


def default_sources():
    return sorted(str(p) for p in (REPO / "src").glob("*/*.c"))


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    ap.add_argument("--out", help="write the list here instead of printing it")
    ap.add_argument("sources", nargs="*", help="C files (default: src/*/*.c)")
    args = ap.parse_args(argv)
    sources = args.sources or default_sources()
    try:
        keys = collect(sources)
    except (KeyError_, OSError) as e:
        print(f"config_keys: {e}", file=sys.stderr)
        return 1
    text = ("# config keys known to the programs, from their config_get_*() calls "
            "(tools/config_keys.py)\n" + "".join(k + "\n" for k in keys))
    if args.out:
        Path(args.out).parent.mkdir(parents=True, exist_ok=True)
        Path(args.out).write_text(text, encoding="utf-8")
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
