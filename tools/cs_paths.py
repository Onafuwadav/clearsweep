#!/usr/bin/env python3
# Finds the main checkout, its dataset link and this repo's commit from any worktree, for the tools.
import os
import re
import subprocess
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TOOLS = Path(__file__).resolve().parent
SHA_RE = re.compile(r"^[0-9a-f]{40}$")


# Returns this repository's commit, with -dirty if files are changed.
# Raises error (the caller's exception class) if git cannot say; the message names tools/ only.
def git_commit(error=RuntimeError):
    try:
        sha = subprocess.run(["git", "rev-parse", "HEAD"], cwd=TOOLS, capture_output=True,
                             text=True, check=True).stdout.strip()
        # --no-optional-locks: do not let git refresh (write) its own index file.
        dirty = subprocess.run(["git", "--no-optional-locks", "status", "--porcelain"], cwd=TOOLS,
                               capture_output=True, text=True, check=True).stdout.strip()
    except OSError as e:
        raise error(f"git cannot report the commit of tools/: {e.strerror}") from None
    except subprocess.CalledProcessError as e:
        raise error(f"git cannot report the commit of tools/: {e}") from None
    if not SHA_RE.match(sha):
        raise error(f"git rev-parse HEAD printed {sha!r}, not a commit id")
    return sha + ("-dirty" if dirty else "")


# Returns the main checkout: the parent of git's common folder, or this repo outside git.
def main_dir():
    try:
        out = subprocess.run(["git", "-C", str(REPO), "rev-parse", "--path-format=absolute",
                              "--git-common-dir"], capture_output=True, text=True, check=True)
        return Path(out.stdout.strip()).parent
    except (OSError, subprocess.CalledProcessError):
        return REPO


# Returns the dataset folder: DATA_DIR from the environment, else the main checkout's `data`
# link, relative to the current folder so that printed paths carry no machine folder names.
def data_dir():
    d = os.environ.get("DATA_DIR") or str(main_dir() / "data")
    return os.path.relpath(d) if os.path.isabs(d) else d


# Returns the converted frames folder, DATA_DIR/frames.
def frames_dir():
    return os.path.join(data_dir(), "frames")
