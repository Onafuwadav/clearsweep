#!/usr/bin/env python3
# Compares the working tree's code with a base commit's, ignoring comments; prints each file
# whose code differs and exits 1 if any does. Run through: make -f dev.mk check-code-unchanged
import argparse
import ast
import os
import re
import subprocess
import sys
import tempfile

C_EXT = (".c", ".h")
SHELL_EXT = (".sh", ".conf", ".mk")
MAKEFILES = ("Makefile", "GNUmakefile", "makefile")


class CheckError(Exception):
    pass


# Takes a git command's arguments, returns its stdout as bytes; raises CheckError on failure.
def git(repo, *args):
    r = subprocess.run(["git", "-C", repo, *args], capture_output=True)
    if r.returncode != 0:
        raise CheckError(f"git {' '.join(args)}: {r.stderr.decode(errors='replace').strip()}")
    return r.stdout


# Takes a path and its bytes, returns "c", "python", "shell", "md" or "bytes".
def kind_of(path, data):
    name = os.path.basename(path)
    if path.endswith(".md"):
        return "md"
    if path.endswith(C_EXT):
        return "c"
    if path.endswith(".py"):
        return "python"
    if path.endswith(SHELL_EXT) or name in MAKEFILES:
        return "shell"
    first = data.split(b"\n", 1)[0]
    if first.startswith(b"#!"):
        if b"python" in first:
            return "python"
        if re.search(rb"\b(ba|da|k|z)?sh\b", first):
            return "shell"
    return "bytes"


# Takes one line of preprocessed C, returns it with every run of whitespace outside string and
# character literals made one space, and the ends stripped.
def squeeze_c_line(line):
    out = []
    quote = None
    i = 0
    while i < len(line):
        ch = line[i]
        if quote:
            out.append(ch)
            if ch == "\\" and i + 1 < len(line):
                out.append(line[i + 1])
                i += 1
            elif ch == quote:
                quote = None
        elif ch in "\"'":
            quote = ch
            out.append(ch)
        elif ch.isspace():
            if out and out[-1] != " ":
                out.append(" ")
        else:
            out.append(ch)
        i += 1
    return "".join(out).strip()


# Takes C source bytes, returns its code with comments removed by gcc and whitespace normalised.
# Raises CheckError if gcc cannot read it.
def c_code(data):
    with tempfile.NamedTemporaryFile(suffix=".c") as f:
        f.write(data)
        f.flush()
        r = subprocess.run(["gcc", "-fpreprocessed", "-dD", "-E", "-P", "-x", "c", f.name],
                           capture_output=True)
    if r.returncode != 0:
        raise CheckError(r.stderr.decode(errors="replace").strip())
    lines = (squeeze_c_line(l) for l in r.stdout.decode(errors="replace").splitlines())
    return "\n".join(l for l in lines if l)


# Removes the docstring (a leading string expression) from every module, class and function,
# and a lone `pass`, so a docstring-only body and a `pass`-only body compare equal.
class _NoDocstrings(ast.NodeTransformer):
    def _strip(self, node):
        self.generic_visit(node)
        body = node.body
        if (body and isinstance(body[0], ast.Expr) and isinstance(body[0].value, ast.Constant)
                and isinstance(body[0].value.value, str)):
            node.body = body = body[1:]
        # A body left with only `pass` once its docstring went counts as the same empty body.
        if len(body) == 1 and isinstance(body[0], ast.Pass):
            node.body = []
        return node

    visit_Module = visit_ClassDef = visit_FunctionDef = visit_AsyncFunctionDef = _strip


# Takes Python source bytes, returns ast.dump() of it without docstrings or line numbers.
# Raises CheckError if it does not parse.
def python_code(data):
    try:
        tree = ast.parse(data)
    except SyntaxError as e:
        raise CheckError(f"does not parse: {e}") from None
    return ast.dump(_NoDocstrings().visit(tree))


# Takes shell, make or .conf bytes, returns them without comment-only lines and blank lines.
# Trailing comments on code lines are kept, so changing one counts as a code change.
def shell_code(data):
    lines = data.decode(errors="replace").splitlines()
    return "\n".join(l for l in lines if l.strip() and not l.lstrip().startswith("#"))


# Takes a file's kind and bytes, returns what must stay equal (None for .md files).
def code_of(kind, data):
    if kind == "md":
        return None
    if kind == "c":
        return c_code(data)
    if kind == "python":
        return python_code(data)
    if kind == "shell":
        return shell_code(data)
    return data


# Takes a repo folder and a base commit, returns the sorted list of differing files, each with
# the reason. Raises CheckError if BASE is not a commit.
def differing(repo, base):
    try:
        git(repo, "rev-parse", "--verify", "--quiet", f"{base}^{{commit}}")
    except CheckError:
        raise CheckError(f"BASE {base} is not a commit") from None
    base_files = set(git(repo, "ls-tree", "-r", "-z", "--name-only", base).decode().split("\0"))
    now_files = set(git(repo, "ls-files", "-z", "--cached", "--others", "--exclude-standard")
                    .decode().split("\0"))
    now_files = {p for p in now_files if os.path.lexists(os.path.join(repo, p))}
    base_files.discard("")
    now_files.discard("")
    found = []
    for path in sorted(base_files | now_files):
        old = git(repo, "show", f"{base}:{path}") if path in base_files else None
        new = None
        if path in now_files:
            with open(os.path.join(repo, path), "rb") as f:
                new = f.read()
        kind = kind_of(path, new if new is not None else old)
        if kind == "md":
            continue
        if old is None or new is None:
            found.append((path, "added" if old is None else "removed"))
            continue
        try:
            if code_of(kind, old) != code_of(kind, new):
                found.append((path, f"{kind} code differs"))
        except CheckError as e:
            found.append((path, f"cannot compare: {e}"))
    return found


def main(argv=None):
    p = argparse.ArgumentParser(description="check that only comments changed since BASE")
    p.add_argument("--base", required=True, help="the commit to compare with")
    p.add_argument("--repo", default=".", help="the repository folder (default: here)")
    args = p.parse_args(argv)
    try:
        found = differing(args.repo, args.base)
    except CheckError as e:
        print(f"check-code-unchanged: {e}", file=sys.stderr)
        return 2
    for path, why in found:
        print(f"check-code-unchanged: {path}: {why}")
    if found:
        print(f"check-code-unchanged: {len(found)} file(s) differ from {args.base} in more "
              "than comments")
        return 1
    print(f"check-code-unchanged: only comments, docstrings and .md files differ from {args.base}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
