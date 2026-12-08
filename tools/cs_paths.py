#!/usr/bin/env python3
# Finds the main checkout and its dataset link from any worktree, for the tools' defaults.
import os
import subprocess
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent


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
