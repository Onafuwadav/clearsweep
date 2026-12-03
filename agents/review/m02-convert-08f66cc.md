Verdict: ACCEPT. One condition: run `make test` again on a checkout of `08f66cc` before merging. I could not run the tests on that commit (see Test run).

## Done when
- `docs/notes/dataset-layout.md` describes the real layout of all three archives: **Met.** The note covers all three archives and every `data.json` field. Its plane counts, z ranges and tile count agree with the index the converter wrote. I did not re-open the zips to check the other figures in it.
- About 1,020 planes: **Met.** `index.txt` has 900 `tile_example` rows from 100 distinct (x, y) tiles, 100 `zea/8` rows and 20 `USAF/11` rows, 1,020 in total. There are 1,020 `.raw` files on disk.
- Every frame is 832 × 624 bytes, and z is absolute: **Met.** All 1,020 `.raw` files are 519,168 bytes (832 × 624). Tile z runs from −2189 to −917, zea/8 from 6895 to 8875 and USAF/11 from 1134 to 2084. Tile `-1000_-1000`, for example, runs −1564 to −1484 in 10-step planes. Nothing starts at 0.
- Nothing extracted from the zips except the frames: **Met, by reading the code.** Each image is read into memory with `zipfile.read` and decoded there. The only files written are `.raw` frames and the two index files, each via a `.tmp` file. `frames/` holds only `.raw` files plus `index.txt` and `index.json`. `raw/` still holds exactly the three zips, last modified 2026-12-02, before the run. I did not repeat the Builder's `strace` check.
- `make test` passes: **Cannot check** (see Test run).

## Findings

The only protected paths changed are `docs/notes/dataset-layout.md`, which the task orders, and the Builder's own `agents/handoff/02.md`. That is allowed.

- **[Low] tools/convert.py:283, a wrong-size zea or USAF image is only caught after the 900 blood-tile frames are written**
  - What: the checks on the blood-tile data run before anything is written, but the 832 × 624 size check on the `_SD` images runs during writing. If one is the wrong size, the run stops with new tile frames on disk next to an `index.txt` from an earlier run, or no index at all. Frames left over from an earlier run are also never removed.
  - Why it matters: `index.txt` and the frames on disk can stop matching without anyone noticing. The handoff says errors stop the run "before any frame is written", which is only true for the blood-tile checks.
  - Fix: check `_SD` sizes in the scan step (Pillow reads the size from the JPEG header without decoding the image). Better still, write into a fresh temporary folder and rename it to `--out` only when the whole run succeeds.

- **[Low] tools/convert.py:194-205, a failed git lookup is written to the index as "unknown"**
  - What: if git cannot be run, the index header records `unknown` instead of a commit.
  - Why it matters: CLAUDE.md requires every output to say which code produced it.
  - Fix: stop with a `ConvertError` when git fails.

- **[Low] tools/convert.py:143-156, 316, a malformed `data.json` crashes with a Python error dump instead of the "STOPPED" message**
  - What: bad JSON, or a `stack_N` entry that is not a JSON object, raises an error that `main` does not catch. The tool still exits non-zero.
  - Fix: also catch `ValueError`, `AttributeError` and `KeyError`, or check the types and raise `ConvertError`.

- **[Low] tools/convert.py, plane spacing and count are not checked**
  - What: the task lists 9 planes per tile 10 steps apart, zea every 20 and USAF every 50. The converter checks none of these. The real output does match: every tile has 9 planes and the z ranges are right.
  - Fix (optional): stop if any tile does not have 9 planes or the spacing is not constant.

- **[Low] docs/notes/dataset-layout.md and agents/handoff/02.md, for David to decide**
  - The note's numbers describe the input archives and were typed in by hand. The task asks for that note, but rule 2 says no number is typed into `docs/` by hand. David should confirm this is acceptable.
  - The handoff reports three places where the data does not match the plan. `a_heights` has 17 or 18 entries and `c_heights` 80 to 82, not exactly 17 and 81. `image_index` is −4, −5 or −6, so it cannot be compared with a scan order. Only the last 9 of each tile's listed heights have images. CLAUDE.md says plan mismatches go to David. These need his decision; the converter itself is unaffected.

I found no bugs in the box filter or the z handling. The box-filter tests check values worked out by hand, not values copied from the converter's own output, and the "stops on mismatch" tests also check that nothing was written.

## Test run
- **The checkout changed during the review.** I read every file under review while it still matched `08f66cc` (spot-checked against `git show 08f66cc:tools/convert.py`). By the time `make test` ran, HEAD was `7c11b10` ("READY FOR REVIEW m04 fix 1"), and `tools/convert.py` and `tools/test_convert.py` were no longer in the folder. Something else switched this worktree. I did not switch it back.
- `make`: succeeded, building `build/tests/test_smoke`.
- `make test`: this ran on `7c11b10`, **not** on `08f66cc`. Output: `test_motion.c: 163 passed, 0 failed`, `test_smoke.c: 2 passed, 0 failed`, Python `Ran 1 test ... OK`. None of the 14 `test_convert.py` tests ran, so this result says nothing about m02.
- To test `08f66cc` without a checkout, I tried to copy its files with `git show` into `build/` and `/tmp`, to `git archive` it, and to load it in memory. Each of these needed permission and was refused.
- `git diff --stat main...08f66cc`: only the 4 expected files. `git diff --stat 56ff262 08f66cc`: only the handoff changed, so the stamp `56ff262` in the index header is the same converter code.
- Read-only checks on `/home/david-onafuwa/clearsweep-data/frames` and `raw/`, with the results given under Done when.

To clear the condition: check out `m02-convert` at `08f66cc`, run `make && make test`, and confirm all 15 Python tests (14 converter, 1 smoke) and the C tests pass.
