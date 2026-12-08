# ClearSweep measurement 6, offline half: the loop metric rule

- git_commit: 7a128e579317e94f28866e63978c095db56aa4d1
- seeds: stacks=19 noise=1902 dark_frame=1903
- jpeg_quality: 75 (source: OpenFlexure server v2.10.1, openflexure_microscope/camera/pi.py line 96 (self.mjpeg_quality: int = 75) used for the MJPEG stream at line 419, with bitrate control off (line 97: mjpeg_bitrate = -1; line 420); read only, not copied. The v3.0.0-beta1 server states no quality: its low-resolution stream uses MJPEGEncoder(100000000), a bitrate of 100 Mbit/s (things/camera/picamera.py line 510))
- jpeg_size: an approximation of OpenFlexure's colour hardware encoder; computed on grey frames (Pillow, in memory, quality 75)
- picks_file: docs/notes/by-eye-picks.csv git_hash bc450e09a54f1138ee9ccb462c351c47c9979cb6
- frames: index.txt of the --frames folder
- libfocus: build/libfocus.so built from lib/focus/focus.c
- versions: python 3.12.3, numpy 1.26.4, Pillow 10.2.0, Pillow libjpeg 8.0
- synthetic: dimmed x0.5 (ASSUMPTION); noisy sigma 5.0 (ASSUMPTION); dark_frame mean 10.0 sigma 2.0 (ASSUMPTION). SYNTHETIC: the conditions dimmed, noisy and dark_frame are made-up changes of the real stacks (seeded), not real frames

Rule: docs/notes/decisions.md, "The loop's metric is chosen by the offline test". Another C metric replaces Brenner only if it passes all three tests. JPEG size cannot win (no C version).

## tenengrad

- Test 1, closer to the by-eye pick: closer than Brenner on 0 stacks; Brenner closer or tied on 20: FAIL
- Test 2, fooled (near-black, dimmed, noisy; SYNTHETIC): 0 times; Brenner 1: PASS
- Test 3, host time per frame: 1.1082 ms; Brenner 0.3848 ms; ratio 2.880 (limit 3): PASS [host timing, not QNX]
- All three: FAIL

## laplacian

- Test 1, closer to the by-eye pick: closer than Brenner on 5 stacks; Brenner closer or tied on 15: FAIL
- Test 2, fooled (near-black, dimmed, noisy; SYNTHETIC): 32 times; Brenner 1: FAIL
- Test 3, host time per frame: 0.5825 ms; Brenner 0.3848 ms; ratio 1.514 (limit 3): PASS [host timing, not QNX]
- All three: FAIL

## normvar

- Test 1, closer to the by-eye pick: closer than Brenner on 0 stacks; Brenner closer or tied on 20: FAIL
- Test 2, fooled (near-black, dimmed, noisy; SYNTHETIC): 2 times; Brenner 1: FAIL
- Test 3, host time per frame: 0.2707 ms; Brenner 0.3848 ms; ratio 0.704 (limit 3): PASS [host timing, not QNX]
- All three: FAIL

Host CPU: 11th Gen Intel(R) Core(TM) i5-1135G7 @ 2.40GHz [host timing, not QNX]

Rule timings, ms per frame, full precision: brenner=0.384762 tenengrad=1.108247 laplacian=0.5825275000000001 normvar=0.2707035 (measured on this run) [host timing, not QNX]

Reached: no other C metric passes all three tests, so Brenner stays.

Loop metric by the rule: brenner
