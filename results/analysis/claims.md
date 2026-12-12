git_commit: 5e5929527456bdbecf90afd77b9a8b109ffe6619

# ClearSweep claim lines

Written by tools/analyse.py from the same input as tables.md, one line per claim rule.

**Claim (m2): MET.** Time to focus (every sweep, EDGE and fault sweeps included), ClearSweep vs stop-and-go, backlash on: the p95s of the 3 repeats do not overlap. Compared: ClearSweep p95s [5701.213, 5698.292, 5705.321] ms; stop-and-go p95s [6868.571, 6861.704, 6860.295] ms. Sweeps not ending ok, per repeat: ClearSweep [0, 0, 0], stop-and-go [0, 0, 0]. ClearSweep's are lower.

**Claim (m3): MET.** p95 wait per capture, inheritance off vs on: at 2 or more load levels, the 3 off p95s all sit above the 3 on p95s. Compared: 0.500 x T: off [15.875, 15.797, 15.833] vs on [0.010, 0.071, 0.093] ms (off all above); 1.000 x T: off [31.810, 31.735, 32.107] vs on [0.020, 0.021, 0.021] ms (off all above); 2.000 x T: off [63.304, 63.066, 62.747] vs on [0.054, 0.097, 0.097] ms (off all above); 4.000 x T: off [67.008, 67.014, 67.005] vs on [0.108, 0.043, 0.092] ms (off all above). Load levels with off all above on: 4 of 4. Stopped scans count with what they recorded: inspectd 4 x T, inheritance off, stopped 3/3.

**Claim (m4): MET.** z error at the moderate timing setting and 100 um/s2, ClearSweep vs plain Flow B, on the p95 of the total absolute per-frame z error (shift plus remainder): ClearSweep's 3 p95s all sit below Flow B's. Compared: ClearSweep [0.181, 0.211, 0.167]; plain Flow B [0.595, 0.548, 0.754].

**Claim (m4): MET.** Usable frames per sweep at the moderate timing setting and 100 um/s2, ClearSweep vs ramps-dropped: ClearSweep's 3 medians all sit above. Compared: ClearSweep [300.000, 300.000, 300.000]; ramps-dropped [294.000, 294.000, 294.000].

**Claim (m5): MET.** Every run finishes with 0 lost tiles, one resume and exactly 1 fault repeat per fault, at the faulted scan position, for each of crash, hang before receive and hang while holding a request. Compared: crash: lost [0, 0, 0, 0, 0], faults [1, 1, 1, 1, 1], resumes [1, 1, 1, 1, 1], fault repeats [1, 1, 1, 1, 1], of them not at the faulted position [0, 0, 0, 0, 0] (0 runs fail); hang_before: lost [0, 0, 0, 0, 0], faults [1, 1, 1, 1, 1], resumes [1, 1, 1, 1, 1], fault repeats [1, 1, 1, 1, 1], of them not at the faulted position [0, 0, 0, 0, 0] (0 runs fail); hang_holding: lost [0, 0, 0, 0, 0], faults [1, 1, 1, 1, 1], resumes [1, 1, 1, 1, 1], fault repeats [1, 1, 1, 1, 1], of them not at the faulted position [0, 0, 0, 0, 0] (0 runs fail).

