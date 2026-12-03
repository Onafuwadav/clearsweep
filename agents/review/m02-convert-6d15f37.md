Verdict: ACCEPT

## Done when
- Met: `docs/notes/dataset-layout.md` describes the real layout of all three archives. It covers the member names, the `_SD`/`_HD` pairs, image sizes, tile folder ranges and the `data.json` fields. The code relies on exactly those field names (`overall.location`, `stack_N.result`, `heights`).
- Met: about 1,020 planes. The real counts in `/home/david-onafuwa/clearsweep-data/frames/index.txt` are 900 tile_example, 100 zea/8 and 20 USAF/11, which is 1020 rows. There are 1020 `.raw` files and the header says `# planes: 1020`.
- Met: every frame file is 832 × 624 bytes and the z values are absolute. No `.raw` file has any size other than 519,168 bytes. zea/8 runs from 6895 to 8875 and USAF/11 from 1134 to 2084. The lowest tile z values are negative and differ from tile to tile, and none is 0. Example row: `tile_example -4000 -3400 0 -1662 -83.1000 ...`.
- Met (checked by reading the code; I did not re-run strace): nothing was extracted from the zips. Only `write_frame` and `write_index` write files, and both write inside the temporary output folder. Each zip member is read into memory with `zipfile`. The data folder holds only `frames/` and `raw/`, with no leftover temporary folders.
- Met: `make test` passes (see Test run).

## Findings

**[Medium] tools/convert.py:373 (`replace_folder`): a rerun goes over the task's 1 GB disk limit**
- **What is wrong:** when `frames/` already exists, the new output is built in full next to it before the old one is deleted. Both are on disk at once, about 2 × 530 MB. The Builder's own measurement was 1,049,013,464 bytes, which is over "Peak disk use stays under 1 GB". The Builder reported this honestly and asked David about it.
- **Why it matters:** this is a stated Build requirement. The laptop is short of space, which is why the task says not to unpack `tile_example.zip` at all.
- **Fix:** David decides. Either accept the limit for the first run only and write down "delete `frames/` before a rerun", or add a `--replace` option that deletes an old `frames/` (one that passes `check_replaceable`) before conversion starts. The second option gives up keeping the old output when a run fails.

**[Low] tools/convert.py:174 and 232: the tile count and plane counts are never checked**
- **What is wrong:** the converter stops if a tile does not have exactly 9 planes. It does not check that there are 100 tiles, or that zea/8 has 100 planes and USAF/11 has 20. Two things pass silently:
  - A tile folder with no images and no `data.json` is skipped, because its member name ends in `/`.
  - Losing the first or last zea plane still passes the spacing check.
- **Why it matters:** later milestones (the 100-tile scan and the 510 MB frame store) rely on these exact counts. Today the real output happens to be correct.
- **Fix:** after scanning, stop unless there are 100 tiles, zea/8 has 100 planes and USAF/11 has 20. Add one synthetic test for each check.

**[Low] tools/convert.py:185–198: some stray archive entries are ignored, not reported**
- **What is wrong:** an entry nested deeper, such as `tile_example/x_y/sub/f`, or a loose file directly under `tile_example/`, is skipped without any message. Unexpected files at the tile level do stop the run, but no test covers that case.
- **Fix:** stop on any member under `tile_example/` that is not a folder entry, `<z>.jpeg` or `data.json`. Add a test for it.

**[Low] tools/convert.py:387: a failed clean-up after a successful swap is reported as a failure**
- **What is wrong:** if `shutil.rmtree(holder)` fails after the new `frames/` is already in place, the error goes up to `main`. `main` then prints `STOPPED` and returns exit code 1, even though the new output is complete and in place. The old copy is also left behind in `.frames.old-*`.
- **Fix:** catch the error from that last `rmtree`, print a warning naming the folder that was left, and return success.

**[Low] agents/handoff/02.md:39–46: the first-round description is out of date**
- **What is wrong:** the earlier section still says "frames and index are written to a `.tmp` file and renamed" and "stops the run before any frame is written". The fix-round section below it describes what the code does now.
- **Fix:** add a line saying the fix-round section replaces those bullets.

**No problems found in the following:**
- The z from the file name is checked against `data.json`.
- x and y from the folder name are checked against `overall.location`.
- µm per step is an option with default 0.05 and is written in the index header.
- The commit, options and resize method per stack are in the header.
- The box filter is correct: integer maths that rounds half up, and it is tested on uneven blocks.
- `_SD` sizes are checked from the JPEG header before any image is decoded.
- Nothing is written into `raw/`.
- The tests are real: the expected values come from the synthetic inputs, not from copied output.
- The only protected paths changed are `docs/notes/dataset-layout.md` and `agents/handoff/02.md`, and the task allows both.

## Test run
- `make` built `build/tests/test_smoke` with no warnings (`-Wall -Wextra -Werror`).
- `make test` result:
  - `tests/test_smoke.c: 2 passed, 0 failed`
  - `Ran 31 tests in 5.878s OK`
- I read the Builder's real output and did not re-run the converter:
  - `grep -v '^#' index.txt | cut -d' ' -f1 | sort | uniq -c` gave 900 tile_example, 20 USAF/11 and 100 zea/8.
  - `find frames -name '*.raw' | wc -l` gave 1020.
  - Files whose size is not 519,168 bytes: 0.
  - Non-frame files: only `index.txt` and `index.json`.
- The output was made from commit `559eda2`. The only file the tip commit `6d15f37` changes is `agents/handoff/02.md` (`git diff --stat 559eda2 6d15f37`), so the code that made the output is the code under review.
- **Could not run:** my own comparisons of the index with the zip member list and the `data.json` heights, and an index-column consistency check. The permission settings blocked those commands. The Builder's handoff says those checks passed, but I have not confirmed that myself.
