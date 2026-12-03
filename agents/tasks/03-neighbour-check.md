# 03: neighbouring-tile focus check          (branch: m03-neighbour-check)

## Goal
Find out whether neighbouring blood tiles are close enough in focus for short sweeps centred on
the last tile's focus (option 1). The script reports; David decides.

## Read first
- docs/plan.md: "Data: which stack does which job" (the four conditions for option 1),
  "`scand` scans in snake order"

## Build
- `tools/neighbour_check.py --frames /home/david-onafuwa/clearsweep-data/frames`:
  - Brenner score for every blood-tile plane (host-side Python, labelled as a host check).
  - Sharpest plane per tile, using absolute z from `index.txt`.
  - Tiles in snake order by their x, y; the z difference in µm between consecutive tiles.
  - Counts: tiles whose sharpest plane is the top or bottom plane; consecutive pairs more than
    2 µm apart.
  - Writes `results/neighbour_check.csv` and `results/neighbour_check.md`, both starting with a
    header giving the git commit, the options and the µm per step used.
- `tools/test_neighbour_check.py`: tests with synthetic stacks whose sharpest plane is known.

## Rules for this task
- The script reports numbers only. It does not say whether option 1 passes.

## David decides
- Whether option 1 holds, from the report.

## Done when
- [ ] Both results files exist and were written by the script.
- [ ] The synthetic tests show the script finds a known sharpest plane and a known difference.
- [ ] `make test` passes.
