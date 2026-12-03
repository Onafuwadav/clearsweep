# Decisions

the owner's decisions on questions the plan or a review left open. Builders and Reviewers read this
file; only the owner changes it.

## Settled
- **Colour copy of the frames (plan item 20): no.** Frames are grey only. A Flow B run with
  OpenFlexure's JPEG-size metric is not planned. (m02)
- **Data differences found while converting: accepted.** The heights lists in each tile's
  `data.json` hold 17–18 and 80–82 entries, not exactly 17 and 81; `image_index` cannot give
  OpenFlexure's scan order, so the optional comparison with it is dropped and snake order stands;
  only the last 9 listed heights have images, and those 9 are the stack. (m02)
- **Numbers in `docs/notes/dataset-layout.md`: accepted.** They describe the input files, not
  results, and were checked against the converter's index. (m02 review)
- **Stage drift is seeded per run**, as the plan's "Repeats" paragraph says: each run draws its
  drift rate from its seed. (m04 review)

- **Converter re-run disk use, about 1.05 GB: accepted.** The old frames are kept until the new
  ones are complete. Not fixed, as the output is correct and re-runs are rare: tile and plane
  counts are not checked, stray archive entries are ignored silently, a clean-up failure after a
  successful swap is reported as a failure. (m02 review)

## Open
- **Option 1, short sweeps centred on the last tile's focus:** waits for task 03's report.
- **The five focus metrics:** task 06 builds Brenner, Tenengrad, variance of the Laplacian,
  normalised variance and Vollath F4; the owner checks them against the handover's metric table.
