#!/usr/bin/env python3
# C sources -> every config key the programs read, one per line, for run_matrix's key check.
import argparse
import re
import sys
from pathlib import Path

DESCRIPTION = 'List every config key the ClearSweep programs know, read from their own code.'

REPO = Path(__file__).resolve().parent.parent
# config_seed() reads them in every process
ALWAYS = ["run.base_seed", "run.repeat"]
CALL = re.compile(r"\bconfig_get_(?:int|double|bool|str)\s*\(")
# After the call's "(": the config, a comma, then the key, which must be a plain literal
# "process.key"; anything else is an error, as this list could then miss it.
KEY_ARG = re.compile(r"[^,()]*,\s*\"([a-z][a-z0-9_]*\.[a-z][a-z0-9_]*)\"\s*,", re.S)


# A config_get_*() call whose key cannot be read; main prints it and exits 1.
class KeyError_(Exception):
    pass


# The C text with block and line comments blanked out (newlines kept, so line numbers and
# offsets stay); with blank_strings, the insides of string literals too.
def strip_comments(text, blank_strings=False):
    out, i, n = [], 0, len(text)
    while i < n:
        if text.startswith("/" "*", i):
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


# The keys of every config_get_*() call in one C file.
def keys_in(path):
    raw = Path(path).read_text(encoding="utf-8")
    text = strip_comments(raw)
    # a call inside a string is not a call
    code = strip_comments(raw, blank_strings=True)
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
    return sorted(str(p) for p in (REPO / "src").glob("*/" "*.c"))


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    ap.add_argument("--out", help="write the list here instead of printing it")
    ap.add_argument("sources", nargs="*", help="C files (default: src/" "*/" "*.c)")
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
