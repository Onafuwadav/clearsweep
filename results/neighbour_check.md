# Neighbouring-tile focus check

```
git_commit: 649f4fa16f3e48706a058eee7199a55b7132885b
options: --frames /home/david-onafuwa/clearsweep-data/frames --out results --row-axis y --threshold-um 2.0
um_per_step: 0.05
um_per_step_source: index.txt header
frames_index_git_commit: 559eda2f011d093fc380a8312e513fd5f1cf813c
kind: host check (Python on the host, not the QNX focus library)
brenner: sum over every row r and column c = 0..W-3 of (I[r,c+2] - I[r,c])^2, 8-bit grey, 64-bit integers, no threshold (Brenner et al. 1976)
order: snake, rows share one y, rows in increasing y, first row in increasing x, then alternating
threshold_um: 2.0
```

Numbers from `tools/neighbour_check.py`. Per-tile values are in `neighbour_check.csv`.

| Count | Value |
| --- | --- |
| Tiles | 100 |
| Consecutive pairs in snake order | 99 |
| Tiles whose sharpest plane is their lowest-z plane | 0 |
| Tiles whose sharpest plane is their highest-z plane | 0 |
| Tiles whose sharpest plane is their lowest-z or highest-z plane | 0 |
| Tiles where more than one plane shares the highest score | 0 |
| Consecutive pairs more than 2.0 µm apart | 93 |
| Median absolute z difference between consecutive tiles (µm) | 3.3000 |
| Largest absolute z difference between consecutive tiles (µm) | 6.3500 |
