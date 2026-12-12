#!/usr/bin/env python3
# Measurement batch folders -> one reproducible .tar.xz and its MANIFEST.txt; also unpacks and checks.
import argparse
import hashlib
import io
import lzma
import os
import shutil
import sys
import tarfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
# noqa: E402  (tools/ is not a package)
import check_results

DESCRIPTION = "Freeze measurement batches into one archive with a manifest, unpack it, or check it."

# The configs whose every repeat stopped at scand's camera-fault limit; they are frozen from the
# stopped batch only, and no other config may be.
STOPPED_CONFIGS = {f"m3-load4T-inherit-off-r{r}" for r in (1, 2, 3)}
# 2000-01-01 00:00:00 UTC, in s: every member's modification time, so two builds match
FIXED_MTIME_S = 946684800
BATCHES_FILE = "batches.txt"
ARCHIVE_NAME = "final.tar.xz"
MANIFEST_NAME = "MANIFEST.txt"


# Input that cannot be frozen, unpacked or checked; main prints it and exits 1.
class FreezeError(Exception):
    pass


# key = value lines of a run.txt -> dict.
def read_run_txt(path):
    out = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        if "=" in line and not line.lstrip().startswith("#"):
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip()
    return out


# A config folder -> its config name from run.txt; FreezeError if absent or not a known config.
def config_of(folder, known):
    run_txt = folder / "run.txt"
    if not run_txt.is_file():
        raise FreezeError(f"{folder}: no run.txt, so its config is unknown")
    name = read_run_txt(run_txt).get("config", "")
    if name not in known:
        raise FreezeError(f"{folder}: run.txt names config '{name}', which is not in configs/")
    return name


# done batch folders (each holding runs/), stopped batch folders, configs folder -> plan:
# {"members": [(archive path, file path)], "batches": [(name, kind, n)], "commit": str}.
# Raises FreezeError on any refusal; nothing is written.
def plan(done, stopped, configs_dir):
    known = {p.stem for p in Path(configs_dir).glob("*.conf")}
    if not known:
        raise FreezeError(f"no .conf files in {configs_dir}")
    formats = check_results.load_formats()
    # config name -> where it came from
    where = {}
    folders, batches, problems = [], [], []
    for kind, roots in (("done", done), ("stopped", stopped)):
        for root in roots:
            root = Path(root)
            base = root / "runs" if kind == "done" else root
            if not base.is_dir():
                raise FreezeError(f"batch folder {base} does not exist")
            subs = sorted(p for p in base.iterdir() if p.is_dir())
            batches.append((root.name, kind, len(subs)))
            for sub in subs:
                name = config_of(sub, known)
                if kind == "done" and sub.name != name:
                    raise FreezeError(f"{sub}: folder name differs from its run.txt config "
                                      f"'{name}'")
                if name in where:
                    problems.append(f"config {name} appears twice: in {where[name]} and {sub}")
                    continue
                where[name] = sub
                folders.append((kind, name, sub))
    stopped_found = {n for k, n, _ in folders if k == "stopped"}
    done_found = {n for k, n, _ in folders if k == "done"}
    missing = sorted(known - done_found - stopped_found)
    if missing:
        problems.append(f"{len(missing)} configs of configs/ are missing: {', '.join(missing)}")
    wrong_done = sorted(STOPPED_CONFIGS & done_found)
    if wrong_done:
        problems.append("these configs must be present as stopped scans, not finished runs: "
                        + ", ".join(wrong_done))
    wrong_stopped = sorted(stopped_found - STOPPED_CONFIGS)
    if wrong_stopped:
        problems.append("only the m3 4 x T inheritance-off configs may be stopped scans, not: "
                        + ", ".join(wrong_stopped))
    commits = {}
    csvs = 0
    members = []
    for kind, name, sub in folders:
        n, _, probs = check_results.check_folder(sub, formats)
        csvs += n
        problems += probs
        for csv in sorted(sub.rglob("*.csv")):
            for line in csv.read_text(encoding="utf-8").split("\n", 4)[:4]:
                if line.startswith("# git_commit: "):
                    commits.setdefault(line[len("# git_commit: "):], []).append(csv)
        top = "runs" if kind == "done" else "stopped"
        for f in sorted(sub.rglob("*")):
            if f.is_symlink() or not (f.is_file() or f.is_dir()):
                problems.append(f"{f}: not a plain file or folder")
            elif f.is_file():
                members.append((f"{top}/{name}/{f.relative_to(sub).as_posix()}", f))
    if len(commits) > 1:
        detail = "; ".join(f"{c}: {len(fs)} files, first {fs[0]}" for c, fs in sorted(commits.items()))
        problems.append(f"the CSVs carry {len(commits)} git_commit stamps, not one: {detail}")
    if not commits and not problems:
        problems.append("no CSV carries a git_commit stamp")
    if problems:
        raise FreezeError(f"{len(problems)} problems; nothing was written:\n  "
                          + "\n  ".join(problems))
    return {"members": sorted(members), "batches": batches, "commit": next(iter(commits)),
            "csvs": csvs}


# The batches.txt text stored in the archive: the commit and each batch's name, kind and count.
def batches_text(p):
    lines = ["# Batches frozen into this archive by tools/freeze.py (make freeze).",
             f"git_commit: {p['commit']}"]
    lines += [f"batch: {name} ({kind}, {n} configs)" for name, kind, n in p["batches"]]
    return "\n".join(lines) + "\n"


# A TarInfo with everything but name and size fixed, so the bytes depend on content alone.
def fixed_info(name, size):
    ti = tarfile.TarInfo(name)
    ti.size = size
    ti.mtime = FIXED_MTIME_S
    ti.mode = 0o644
    ti.uid = ti.gid = 0
    ti.uname = ti.gname = ""
    ti.type = tarfile.REGTYPE
    return ti


# plan -> the .tar.xz bytes: members sorted by name, xz preset 9 (as xz -9), CRC64 check.
def archive_bytes(p):
    entries = [(BATCHES_FILE, batches_text(p).encode("utf-8"))]
    entries += [(name, Path(f).read_bytes()) for name, f in p["members"]]
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        for name, data in sorted(entries):
            tar.addfile(fixed_info(name, len(data)), io.BytesIO(data))
    return lzma.compress(buf.getvalue(), format=lzma.FORMAT_XZ, check=lzma.CHECK_CRC64, preset=9)


# Unpacked archive folder, archive bytes -> MANIFEST.txt text; reads only what the archive holds.
def manifest_text(folder, archive):
    folder = Path(folder)
    info = {}
    batches = []
    for line in (folder / BATCHES_FILE).read_text(encoding="utf-8").splitlines():
        if line.startswith("git_commit: "):
            info["commit"] = line[len("git_commit: "):]
        elif line.startswith("batch: "):
            batches.append(line[len("batch: "):])
    files = sorted(p for p in folder.rglob("*") if p.is_file())
    rel = [p.relative_to(folder).as_posix() for p in files]
    done = {r.split("/")[1] for r in rel if r.startswith("runs/")}
    stopped = {r.split("/")[1] for r in rel if r.startswith("stopped/")}
    lines = ["# ClearSweep measurement archive manifest, written by tools/freeze.py (make freeze).",
             "# Each file line: sha256, size in bytes, path inside the archive.",
             f"archive: {ARCHIVE_NAME}",
             f"archive sha256: {hashlib.sha256(archive).hexdigest()}",
             f"git_commit: {info.get('commit', '')}",
             f"batches: {'; '.join(batches)}",
             f"configs done: {len(done)}",
             f"configs stopped: {len(stopped)}",
             f"csv files: {sum(1 for r in rel if r.endswith('.csv'))}",
             f"files: {len(rel)}"]
    for p, r in zip(files, rel):
        lines.append(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.stat().st_size}  {r}")
    return "\n".join(lines) + "\n"


# archive file -> folder, emptied first; only plain files under safe names are written.
def unpack(archive, folder):
    folder = Path(folder)
    if folder.exists():
        shutil.rmtree(folder)
    folder.mkdir(parents=True)
    try:
        with tarfile.open(archive, mode="r:xz") as tar:
            for m in tar.getmembers():
                if not m.isfile():
                    raise FreezeError(f"{archive}: member {m.name} is not a plain file")
            # filter="data": refuses absolute names, '..' and links leaving the folder
            tar.extractall(folder, filter="data")
    except (OSError, tarfile.TarError, lzma.LZMAError) as e:
        raise FreezeError(f"cannot unpack {archive}: {e}") from None


# Bytes -> path, through a temporary file and a rename, so a reader never sees half a file.
def write_atomic(path, data):
    tmp = Path(str(path) + ".tmp")
    tmp.write_bytes(data)
    os.replace(tmp, path)


# Checks, builds the archive, unpacks it into work to write the manifest, then writes both to out.
def cmd_freeze(a):
    p = plan(a.done, a.stopped, a.configs)
    data = archive_bytes(p)
    work = Path(a.work)
    tmp_archive = work / ARCHIVE_NAME
    work.mkdir(parents=True, exist_ok=True)
    tmp_archive.write_bytes(data)
    unpack(tmp_archive, work / "unpacked")
    manifest = manifest_text(work / "unpacked", data)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    write_atomic(out / ARCHIVE_NAME, data)
    write_atomic(out / MANIFEST_NAME, manifest.encode("utf-8"))
    head = [ln for ln in manifest.splitlines() if not ln.startswith("#")][:8]
    print("\n".join(head))
    print(f"freeze: wrote {out / ARCHIVE_NAME} ({len(data)} bytes) and {out / MANIFEST_NAME}")
    return 0


# Unpacks the archive into the --out folder, emptied first.
def cmd_unfreeze(a):
    unpack(a.archive, a.out)
    print(f"unfreeze: unpacked {a.archive} into {a.out}")
    return 0


# Unpacks into work, recomputes the manifest and compares; prints the first difference.
def cmd_check(a):
    archive = Path(a.archive)
    if not archive.is_file() or not Path(a.manifest).is_file():
        raise FreezeError(f"{archive} or {a.manifest} is missing; run make freeze first")
    unpack(archive, a.work)
    fresh = manifest_text(a.work, archive.read_bytes()).splitlines()
    committed = Path(a.manifest).read_text(encoding="utf-8").splitlines()
    for n, (x, y) in enumerate(zip(committed, fresh), 1):
        if x != y:
            print(f"freeze-check: DIFFERS at line {n}:\n  committed: {x}\n  recomputed: {y}")
            return 1
    if len(committed) != len(fresh):
        print(f"freeze-check: DIFFERS: committed manifest has {len(committed)} lines, "
              f"recomputed {len(fresh)}")
        return 1
    print(f"freeze-check: {a.manifest} matches the unpacked archive ({len(fresh)} lines)")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=DESCRIPTION)
    sub = ap.add_subparsers(dest="cmd", required=True)
    f = sub.add_parser("freeze", help="check the batches and write the archive and manifest")
    f.add_argument("--done", action="append", default=[], help="a batch folder holding runs/")
    f.add_argument("--stopped", action="append", default=[], help="a folder of stopped scans")
    f.add_argument("--configs", default="configs")
    f.add_argument("--work", required=True, help="scratch folder for the unpacked check")
    f.add_argument("--out", required=True)
    u = sub.add_parser("unfreeze", help="unpack the archive")
    u.add_argument("--archive", required=True)
    u.add_argument("--out", required=True)
    c = sub.add_parser("check", help="unpack and compare with the committed manifest")
    c.add_argument("--archive", required=True)
    c.add_argument("--manifest", required=True)
    c.add_argument("--work", required=True)
    a = ap.parse_args(argv)
    try:
        return {"freeze": cmd_freeze, "unfreeze": cmd_unfreeze, "check": cmd_check}[a.cmd](a)
    except (FreezeError, check_results.DocError) as e:
        print(f"freeze.py: STOPPED: {e}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
