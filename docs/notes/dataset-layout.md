# Dataset layout: the three OpenFlexure archives

Found on 2026-12-03 by reading the archives in place with Python's `zipfile` and Pillow
(`Image.open` reads only the JPEG header to get the size). Nothing was extracted to disk.
Archives are in `/home/david-onafuwa/clearsweep-data/raw/`.

## USAF.zip (stack 11)

- 41 members: the folder `11/` and 40 JPEGs.
- Each plane is a pair `11/<z>_HD.jpeg` and `11/<z>_SD.jpeg`, `<z>` the stage height in steps.
- 20 planes, z from 1134 to 2084, every 50 steps.
- `_SD`: 832 × 624, RGB, all 20 checked. `_HD`: 3280 × 2464, RGB (first one checked).
- No `data.json`.

## zea.zip (stack 8)

- 202 members: the folder `8/`, 200 JPEGs and one `8/graph.png` (445 × 277, RGBA).
- Same naming as USAF: `8/<z>_HD.jpeg` and `8/<z>_SD.jpeg`.
- 100 planes, z from 6895 to 8875, every 20 steps.
- `_SD`: 832 × 624, RGB, all 100 checked. `_HD`: 3280 × 2464, RGB (first one checked).
- No `data.json`.

## tile_example.zip (blood smear tiles)

- 1101 members: the folder `tile_example/`, 100 tile folders, 900 JPEGs, 100 `data.json`.
  The JPEGs and JSON files are deflate-compressed inside the zip; the folders are stored.
- Tile folders are `tile_example/<x>_<y>/`, x and y in steps.
  x is one of -4000, -3000, ..., 5000 (10 values, 1000 apart);
  y is one of -3400, -2600, ..., 3800 (10 values, 800 apart). All 100 combinations exist.
- Every folder holds exactly 9 JPEGs named `<z>.jpeg` (z in steps, can be negative, e.g.
  `-1484.jpeg`), 10 steps apart, and one `data.json`.
- Every JPEG checked (the lowest-z one of each tile) is 3280 × 2464, RGB. There are no
  smaller copies.
- Lowest image z over all tiles is -2189, highest is -917.

### data.json fields

Top level: `overall` plus one or more `stack_N` objects (`stack_0`, `stack_1`, ...).

`overall` (same four keys in all 100 files):

| Key | What it holds |
| --- | --- |
| `location` | `[x, y]`; equals the folder name in all 100 tiles |
| `failed stacks` | number of `stack_N` objects before the successful one; equals (number of stacks − 1) in all 100 |
| `image_index` | -4, -5 or -6. In 76 of 100 tiles, `heights[len(heights) + image_index]` of the successful stack is the height with the largest `sharpness`. In the other 24 it is not. Its exact meaning is not confirmed. It is not a scan order. |
| `time taken` | a number between 44 and 209; unit not stated |

`stack_N` keys: `a_heights`, `a_sizes`, `c_heights`, `c_sizes`, `heights`, `lag`, `result`,
`sharpness`; 22 of the 122 stack objects also have `images_captured`.

- Stacks per tile: 1 in 90 tiles, 2 in 6, and 3, 4, 5 and 8 in one tile each.
- `result`: exactly one stack per tile is `"success"`, and it is always the last one. The others
  are `"Too close to peak"` (19; `heights` and `sharpness` are the empty string `""`),
  `"too far"` (2) and `"Clearly decreasing"` (1); those three have 9 or 10 heights as a list.
- In the successful stack, `heights` is a list of 9 to 20 integer heights, 10 steps apart, and
  `sharpness` has one number per height.
- **The 9 image files are always the last 9 entries of the successful stack's `heights`.**
  Every file name z appears in that list, in all 100 tiles. The earlier heights in the list
  have no image in the archive.
- `a_heights`/`a_sizes`: 17 or 18 floats each. `c_heights`/`c_sizes`: 80, 81 or 82 floats.
  In the tile checked by hand (`-1000_-1000`) the `a_heights` span about -2416 to -1862 and
  the `c_heights` about -3109 to -458, much wider than the 80-step image stack.
- `lag`: an integer, from -56 to 196 over the 100 tiles.

## What the converter relies on

- Tile x, y: from the folder name, checked against `overall.location`.
- Plane z: from the file name, checked against the `heights` of the one stack whose `result`
  is `"success"`. A mismatch stops the converter.
- zea/8 and USAF/11: z from the file name; only `_SD` copies are used, size checked.
- `graph.png` and all `_HD` copies are not used.
