# 02: convert the OpenFlexure stacks          (branch: m02-convert)

## Goal
`tools/convert.py` turns the three OpenFlexure archives into 8-bit grey 832 × 624 raw frames
plus an index that C code can read, with every plane at its real stage height.

## Read first
- docs/plan.md: "Flow E", "Data: which stack does which job", "Every tile sits at its real
  stage height"

## What is already known about the data
- `/home/david-onafuwa/clearsweep-data/raw/` holds `tile_example.zip` (3.8 GB), `USAF.zip` and `zea.zip`.
  The laptop does not have room to unpack `tile_example.zip`, so read every archive in place
  with Python's `zipfile`. Never extract a whole archive to disk.
- `tile_example.zip` holds `tile_example/<x>_<y>/` folders (100 tiles; x and y in steps, can be
  negative), each with 9 full-resolution JPEGs named by z height in steps (for example
  `-1484.jpeg`, 10 steps apart) and one `data.json`.
- `zea.zip` holds stack `8`: 100 planes, 20 steps apart, z from 6895 to 8875, each as
  `<z>_HD.jpeg` and `<z>_SD.jpeg` (200 images).
- `USAF.zip` holds stack `11`: 20 planes, 50 steps apart, z from 1134 to 2084, each as
  `<z>_HD.jpeg` and `<z>_SD.jpeg` (40 images).
- For zea and USAF, use the `_SD` copies; check their size is 832 × 624. The blood tiles have
  no SD copies, so they are shrunk with the box filter. Record the method per stack in the index.

## Build
- First inspect all three archives from inside the zips (member names, image sizes, the fields
  in a few `data.json` files). Write what you found in `docs/notes/dataset-layout.md` before
  writing the converter. Do not guess field names.
- `tools/convert.py --raw /home/david-onafuwa/clearsweep-data/raw --out /home/david-onafuwa/clearsweep-data/frames`:
  - Converts each plane to 8-bit grey at 832 × 624: the `_SD` copies for zea and USAF, and the
    full-resolution blood-tile images shrunk with a box filter (averaging).
  - Converts only the stacks the plan uses: all 100 blood tiles, zea/8 and USAF/11.
  - Writes `index.txt` (one line per plane: stack, tile x, tile y, plane, absolute stage z in
    steps, z in µm, width, height, file) and `index.json` with the same content.
  - Tile x and y come from the folder name; z comes from the file name and `data.json`, never
    renumbered from zero. If the two disagree, stop and report it.
  - µm per step is a command-line option, default 0.05, and is written into the index header.
  - The index header records the git commit, the options used and the resize method.
  - Peak disk use stays under 1 GB: read one image at a time from the zip.
- `tools/test_convert.py`: unit tests on small synthetic zips made inside the test (not the
  real data).

## Rules for this task
- Python 3 with Pillow and NumPy. If either is missing, stop and tell David to run
  `sudo apt install python3-pil python3-numpy`.
- Never write inside `/home/david-onafuwa/clearsweep-data/raw/`.

## David decides
- Whether to keep a colour copy for the optional JPEG-size run of Flow B (plan item 20).

## Done when
- [ ] `docs/notes/dataset-layout.md` describes the real layout of all three archives.
- [ ] Running the converter produces about 1,020 planes: 100 blood tiles × 9, zea/8 × 100,
      USAF/11 × 20. Report the real counts.
- [ ] Every frame file is 832 × 624 bytes; the index z values are absolute, not starting at 0 per tile.
- [ ] Nothing was extracted from the zips to disk apart from the converted frames.
- [ ] `make test` passes.
