# ClearSweep measurement 6, offline half: summary

- git_commit: 12e3d5815452fa1e0d7b6d1ae6aded6a508a2211
- seeds: stacks=19 noise=1902 dark_frame=1903
- jpeg_quality: 75 (source: OpenFlexure server v2.10.1, openflexure_microscope/camera/pi.py line 96 (self.mjpeg_quality: int = 75) used for the MJPEG stream at line 419, with bitrate control off (line 97: mjpeg_bitrate = -1; line 420); read only, not copied. The v3.0.0-beta1 server states no quality: its low-resolution stream uses MJPEGEncoder(100000000), a bitrate of 100 Mbit/s (things/camera/picamera.py line 510))
- jpeg_size: an approximation of OpenFlexure's colour hardware encoder; computed on grey frames (Pillow, in memory, quality 75)
- picks_file: docs/notes/by-eye-picks.csv git_hash bc450e09a54f1138ee9ccb462c351c47c9979cb6
- frames: index.txt of the --frames folder
- libfocus: build/libfocus.so built from lib/focus/focus.c
- versions: python 3.12.3, numpy 1.26.4, Pillow 10.2.0, Pillow libjpeg 8.0
- synthetic: dimmed x0.5 (ASSUMPTION); noisy sigma 5.0 (ASSUMPTION); dark_frame mean 10.0 sigma 2.0 (ASSUMPTION). SYNTHETIC: the conditions dimmed, noisy and dark_frame are made-up changes of the real stacks (seeded), not real frames

Stacks: 20 (zea/8, USAF/11, tile_example/-1000_1400, tile_example/-2000_-2600, tile_example/-2000_1400, tile_example/-2000_3800, tile_example/-3000_1400, tile_example/-4000_-2600, tile_example/-4000_-3400, tile_example/-4000_3000, tile_example/0_-1800, tile_example/0_-3400, tile_example/1000_-1000, tile_example/1000_-200, tile_example/2000_1400, tile_example/2000_2200, tile_example/2000_3000, tile_example/3000_-3400, tile_example/3000_2200, tile_example/4000_2200). Criteria: Sun, Duthaler, Nelson; authors' copy https://amnl.mie.utoronto.ca/data/J7.pdf (title printed: "Autofocusing Algorithm Selection in Computer Microscopy"), section V "Ranking Methodology"; see tools/m6_offline.py for each definition and its ASSUMPTIONs.
Each cell is the mean over the stacks. Conditions other than `original` are SYNTHETIC. jpeg_size is an approximation of OpenFlexure's colour hardware encoder; computed on grey frames.

## Accuracy (planes from the by-eye pick; lower is better)

| metric | original | dimmed | noisy | dark_frame |
| --- | --- | --- | --- | --- |
| brenner | 0.35 | 0.35 | 0.3 | 0.35 |
| tenengrad | 0.35 | 0.35 | 0.35 | 0.35 |
| laplacian | 0.35 | 0.4 | 1.05 | 2.15 |
| normvar | 1.5 | 1.5 | 1.6 | 1.5 |
| jpeg_size | 0.6 | 1.05 | 1 | 0.725 |

## Accuracy (um from the by-eye pick)

| metric | original | dimmed | noisy | dark_frame |
| --- | --- | --- | --- | --- |
| brenner | 0.2 | 0.2 | 0.175 | 0.2 |
| tenengrad | 0.2 | 0.2 | 0.2 | 0.2 |
| laplacian | 0.7 | 0.725 | 1.75 | 1.788 |
| normvar | 0.9 | 0.9 | 0.95 | 0.9 |
| jpeg_size | 0.725 | 1.85 | 1.75 | 1.038 |

## Range (planes between the local minima; higher is better)

| metric | original | dimmed | noisy | dark_frame |
| --- | --- | --- | --- | --- |
| brenner | 11.3 | 11.25 | 9.45 | 7.725 |
| tenengrad | 11.95 | 11.9 | 9.85 | 7.625 |
| laplacian | 9.05 | 9.05 | 6.75 | 4.05 |
| normvar | 11.55 | 11.55 | 11.8 | 7.6 |
| jpeg_size | 11.5 | 11.35 | 9.65 | 7.225 |

## Number of false maxima (lower is better)

| metric | original | dimmed | noisy | dark_frame |
| --- | --- | --- | --- | --- |
| brenner | 0.65 | 0.65 | 1.2 | 1.65 |
| tenengrad | 0.5 | 0.5 | 1.1 | 1.5 |
| laplacian | 1.1 | 1.2 | 2.15 | 1.85 |
| normvar | 0.65 | 0.6 | 0.65 | 1.65 |
| jpeg_size | 0.6 | 0.6 | 1 | 1.55 |

## Width at 50 % (planes; lower is better)

| metric | original | dimmed | noisy | dark_frame |
| --- | --- | --- | --- | --- |
| brenner | 5.711 | 5.708 | 5.685 | 5.147 |
| tenengrad | 5.782 | 5.781 | 5.763 | 5.21 |
| laplacian | 4.216 | 4.228 | 4.545 | 0.5889 |
| normvar | 6.622 | 6.615 | 6.633 | 6.107 |
| jpeg_size | 6.21 | 6.533 | 6.271 | 5.728 |

## Noise level (lower is better)

| metric | original | dimmed | noisy | dark_frame |
| --- | --- | --- | --- | --- |
| brenner | 0.07073 | 0.07077 | 0.08915 | 3.11 |
| tenengrad | 0.06795 | 0.06794 | 0.07063 | 3.057 |
| laplacian | 0.1527 | 0.1535 | 0.6175 | 1.316 |
| normvar | 0.02925 | 0.02946 | 0.02958 | 3.932 |
| jpeg_size | 0.2547 | 0.1679 | 0.08574 | 4.136 |

## Fooled (SYNTHETIC; stacks out of 20)

| metric | dimmed | noisy | dark_frame | total |
| --- | --- | --- | --- | --- |
| brenner | 0 | 1 | 0 | 1 |
| tenengrad | 0 | 0 | 0 | 0 |
| laplacian | 1 | 11 | 20 | 32 |
| normvar | 0 | 2 | 0 | 2 |
| jpeg_size | 3 | 5 | 1 | 9 |

## Host timing, not QNX

Median ms per frame through build/libfocus.so over 1020 frames (every frame of index.txt). [host timing, not QNX]
CPU: 11th Gen Intel(R) Core(TM) i5-1135G7 @ 2.40GHz [host timing, not QNX]

| metric | median ms per frame |
| --- | --- |
| brenner | 0.3709 [host timing, not QNX] |
| tenengrad | 1.0521 [host timing, not QNX] |
| laplacian | 0.5508 [host timing, not QNX] |
| normvar | 0.2537 [host timing, not QNX] |

## For the owner (task 19, "the owner decides")

- Dark-frame guard: 0 planes of index.txt rejected (listed in m6-guard.csv with mean and brightest-1 % level).
- Peak fit: 1 stack and metric pairs with EDGE or LOW_SIGNAL whose by-eye pick is not an end plane (m6-fit.csv, for_david = yes).
