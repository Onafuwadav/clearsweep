<div align="center">
  <h1>ClearSweep</h1>

  <p>
    Real-time microscope autofocus system built on QNX 8.0 with fault tolerant slide scanning, priority scheduling and crash recovery
    

  <a href="LICENSE">
    <img src="https://img.shields.io/badge/License-MIT-yellow.svg" alt="License: MIT" />
  </a>
  <a href="https://github.com/Onafuwadav/clearsweep/actions/workflows/host-tests.yml">
    <img src="https://github.com/Onafuwadav/clearsweep/actions/workflows/host-tests.yml/badge.svg" alt="Build" />
  </a>
  <a href="Vid Link">
    <img src="https://img.shields.io/badge/Demo_Video-%23FF0000.svg?logo=YouTube&logoColor=white" alt="Video Link" />
  </a>
  <a href="https://www.linkedin.com/in/david-onafuwa/" >
    <img src="https://custom-icon-badges.demolab.com/badge/LinkedIn-0A66C2?logo=linkedin-white&logoColor=fff" alt="LinkedIn" loading="lazy" />
  </a>
  <!-- Tech Stack -->

  <a href="https://en.cppreference.com/w/c">
    <img src="https://img.shields.io/badge/C-00599C?logo=c&logoColor=white" height="30">
  </a>
  <a href="https://www.python.org/">
    <img src="https://img.shields.io/badge/Python-3776AB?style=flat&logo=python&logoColor=white" height="30">
  </a>
  <a href="https://developer.mozilla.org/docs/Web/HTML/">
    <img src="https://img.shields.io/badge/HTML-%23E34F26.svg?logo=html5&logoColor=white" height="30">
  </a>
  <a href="https://developer.mozilla.org/docs/Web/JavaScript/">
    <img src="https://img.shields.io/badge/JavaScript-F7DF1E?style=flat&logo=javascript&logoColor=black" height="30">
  </a>
  <a href="https://www.qemu.org/">
    <img src="https://img.shields.io/badge/QEMU-KVM-FF6600?style=flat&logo=qemu&logoColor=white" height="30">
  </a>
  <a href="https://www.qnx.com/">
    <img src="https://img.shields.io/badge/QNX-8.0-2F4F4F?style=flat" height="30">
  </a>
</p>
</div>



# Contents
- [About the Project](#about-the-project)
    - [The Problem](#the-problem)
    - [What ClearSweep does](#what-clearsweep-does)
    - [How it works](#how-it-works)
    - [Project Structure](#project-structure)
    - [Results](#results)
    - [Limits](#limits)
- [Getting Started](#getting-started)
    - [Prerequisites](#prerequisites)
    - [Installation](#installation)
- [Usage](#usage)
    - [Testing](#testing)
- [Future Work](#future-work)
- [Acknowledgements](#acknowledgements)

# About the Project
<details>
  <summary>Dashboard screenshot</summary>

  <img src="docs/images/dashboard10.png" alt="Dashboard during a camera fault">
  <img src="docs/images/dashboard14.png" alt="Dashboard after camera restart">
 </details>

## The problem
- Automated microscopes must refocus at every tile due to the stage moving over a curved path changing focus every tile or to account for any focal drift occurring
- If scan does not stay in focus it may become blurred, making analysis inconsistent and unreliable
- The stop-and-go approach is slow because having to accelerate, decelerate, settle and wait before continuing, also stuck cameras and failed process interrupt scans potentially leaving tiles incomplete
- But continuous scanning approach introduces its own challenges of syncing camera capture timing, stage movement, and image coordinates while multiple processes compete for CPU resources
- During continuous scanning, the microscope stage is constantly moving, meaning the camera may capture images between targeted positions, making the intended stage position different from its actual position at the moment of image capture.

## What ClearSweep does
- Brenner gradient is used as the focus metric to score image sharpness for each frame fitting a focus curve with the best scores to identify the optimal focus position for each tile 
- The camera capture timestamps are used alongside the stage's planned motion and its acceleration ramps to estimate the stage position each frame was taken from instead of assuming the frame was taken at a intended position. This reducing timing errors while improving spatial accuracy and motion synchronisation
- Separates responsibilities between multiple QNX processes: stage control, camera acquisition, autofocus, scanning, supervision, inspection and HTTP communication 
- Uses priority inheritance which is where a server runs at the priority of whoever is waiting on it, so lower-priority AI work can't delay a camera capture.
- QNX inter-process message passing so processes can coordinate without the need for all functionality to be in one application 
- Has a supervisor monitoring and restarts the camera processs if it crashes or stops answering and then the scan resumes at the tile where it stopped with no tiles lost
- The scanning process keeps progress information so completed tiles are retained and scanning can resume without repeating previous tiles in case of stops or crashes
- Uses kernel level security policy on guest limits which processes may reach each device
- Makes a live dashboard served from QNX to draw the focus curve as each sweep happens alongside scan progress and camera restarts statistics

## How it works
<details>
  <summary>Architecture Diagram</summary>
  <img src="docs/images/Clearsweep.png" alt="ClearSweep architecture diagram">
 </details>


## Project Structure
```
.
├── README.md
├── LICENSE                 # MIT. OpenFlexure images not included 
├── Makefile                # All build, test, guest, measurement and analysis steps
├── include/
│   └── clearsweep.h        # Shared message formats, paths and shared-memory layouts
├── src/                    # QNX programs 
│   ├── staged/             # Simulated focus stage
│   ├── camd/               # Simulated camera
│   ├── focusd/             # Sweep, focus metric, fitting, final approach
│   ├── scand/              # Tile scans and progress saved after every tile
│   ├── superd/             # Supervisor stores frames, pings/restarts camd
│   │   └── stacks.conf     # Which focal stacks the frame store loads
│   ├── inspectd/           # Synthetic AI load to stress test the scheduler
│   ├── httpd/              # Web dashboard, live stream, posts autofocus info
│   └── csctl/              # Cmd line control and status also starts scand
├── lib/                    # C libraries shared by programs and host tests
│   ├── focus/              # Focus metrics and peak fit in C
│   ├── frameclock/, motion/, sweep/   # Frame timing / z estimate, stage motion plan
│   ├── scan/, tiles/, store/          # Scan progress file, tile numbering, frame store
│   ├── config/, stamp/                # Config files and stamped CSV output
│   └── stats/, http/                  # Stats ring, HTTP request parsing
├── dashboard/
│   └── index.html          # Live dashboard served by httpd
├── secpol/
│   └── clearsweep.policy   # QNX security policy: types, path rules and stage permissions
├── qnx/                    # QEMU guest scripts: build image, start/stop, deploy, run-info, watchdog
├── bench/                  # Priority inheritance benchmark and QNX behaviour checks
├── configs/                # Per measurement run config (generated by make configs)
├── tools/                  # Python and shell host tools
│   ├── convert.py          # Convert OpenFlexure archives to frames and index's 
│   ├── analyse.py          # Creates Tables, plots for measurements 2-5
│   ├── m6_offline.py       # Measurement 6 focus metric test and reference focus 
│   ├── check_results.py    # Checks every results CSV against published format
│   ├── run_matrix, matrix.sh          # Unattended measurement that runs in guest
│   ├── scan_test.sh, demo.sh, ...     # Guest tests and demo drivers
│   ├── qnx/                # Small guest helpers, probes and test configs
│   └── test_*.py           # Python unit tests (run by make test)
├── tests/                  # C host unit tests and tests/qnx/ (make qnx-test in guest)
├── results/                # Commit stamped results
└── docs/
    ├── plan.md             # Design and measurement plan
    ├── results-format.md   # Every CSV format
    └── notes/              # Decisions, citations, method notes, dataset layout
```

Not committed: 
- build/ - all build output
- data/ - raw archives and converted frames
- qnx-guest/ and qnx-guest-secpol/ - guest folders


### The processes

| Process | Job | Priority |
|---|---|---|
| staged | Controls stage movement, executes motion plans and provides stage position information | 10 |
| camd | Manages camera operations, captures image frames and records capture timestamps | 10 |
| focusd | Calculates image sharpness of each frame and determines focus positions | 50 |
| scand | Coordinates scanning workflow and saves progress after each tile in case of camera fault  | 30 |
| superd | Supervises processes, detects crashes or hangs and restarts camera and coordinates recovery | 60 |
| inspectd | Synthetic AI load simulates inspection work like compute heavy img analysis to stress test scheduler | 20 |
| csctl | Command line for configuring, starting, controlling, monitoring scans and starting scand | default |
| httpd | A small web server that acts as an autofocus endpoint,  status page and live dashboard | 15 |

- `staged` and `camd` are deliberately at 10 since they're servers that run at the priority of whoever is asking, so when `focusd` (50) asks `camd` for a frame, `camd` runs at 50, above the AI load at 20
- `staged` and `camd` are rasied by inheritance but `camd` is fixed at 10 when inheritance is off for comparison tests

### Main QNX features

<details>
  <summary>IPC Message Passing</summary>
    <ul>
    <li>Used for communication between the processes coordinating stage movement, camera acquisition, autofocus & scanning</li>
    <li>Uses MsgSend(), MsgReceive() and MsgReply() to exchange messages</li>
  </ul>
</details>

<details>
  <summary>Timer Timeouts</summary>
  <ul>
    <li>Bounds every wait for the camera, so a hung camera can't freeze autofocus preventing processes waiting indefinitely for responses by attaching timeouts to blocking operations such as message passing</li>
    <li>The one exception is open() which connects a program to a device path such as /dev/cam0 but QNX's timeout call can't cover it, so a camera that hangs at that moment is caught by superd's pings and restarted instead/li>
  </ul>
</details>

<details>
  <summary>Resource Managers</summary>
  <ul>
    <li>Provide standard interfaces for accessing hardware and simulated devices</li>
    <li>Exposes devices through paths such as /dev/focus, /dev/focus_sim and /dev/cam0</li>
  </ul>
</details>

<details>
  <summary>Pulses</summary>
  <ul>
    <li>Are small event notifications sent through QNX channels enabling lightweight asynchronous notifications without always requiring full message exchanges</li>
    <li>Timers notify a program by sending a pulse to its own channel, so a program can wait for timer events and messages in one place</li>
    <li>focusd uses timer pulses to pace frame captures, and staged uses them to know when a stage move has finished</li>
  </ul>
</details>

<details>
  <summary>Timers</summary>
  <ul>
    <li>They support periodic operations and time sensitive coordination by generating notifications at configured intervals</li>
  </ul>
</details>

<details>
  <summary>Priority</summary>
  <ul>
    <li>Priority inheritance make lower priority processes run at the higher priority equal to the priority of whatever processes is waiting on it to prevent lower priority work from delaying important processes</li>
    <li>_NTO_CHF_FIXED_PRIORITY turns inheritance off so focusd and superd never have their priority lowered, and camd uses it as the 'inheritance off' setting in the experiments</li>
  </ul>
</details>

<details>
  <summary>Supervisor management</summary>
  <ul>
    <li>Child exit notifications allows the supervisor to detect when its child processes crash and help initiate recovery</li>
    <li>In this case superd is notified when a monitored child process terminates and for catching hanging superd pings camd every 500 ms with a 2s deadline and when the ping isn't answered camd is killed and restarted</li>
    <li>posix_spawn() allows supervisors to launch and manage system services such as creating child processes programmatically from superd</li>
  </ul>
</details>

<details>
  <summary>Shared Memory</summary>
  <ul>
    <li>This is used to enable more efficient sharing of image frames and performance statistics without having to repeatedly copy large amounts of data</li>
    <li>Shared memory structures are used to make data such as frame stores and statistics ring accessible by multiple processes</li>
  </ul>
  </details>

  <details>
  <summary>Security Policy</summary>
  <ul>
    <li>Secpol uses QNX security policies to manages process permissions and resource access to certain hardware and system resources helping improving isolation and security</li>
    <li>On the security policy guest, the kernel decides who may register each device path and who may connect to each process</li>
    <li>In this case only staged may register the stage paths, and inspectd and httpd can't reach the stage. staged also checks each caller's security type, so only camd may read the true z and only focusd and scand may move the stage</li>
  </ul>
</details>


### One autofocus, step by step
1. `scand` sends a QNX message to `focusd` asking it to focus the tile
2. `focusd` moves the stage below the start, then back up, to take up backlash 
    - Backlash is the slack in the stage's gears so when the motor changes direction, it turns a little before the stage moves. Always finishing the move in the same direction removes that error.
3. `focusd` sends a message to `camd`, with a 66.7 ms deadline, asking for its frame clock then starts a smooth sweep through focus
4. `camd` gives each frame, tagged with its capture time to `focusd` which works out each frame's z position from the timestamp and the stage's plan, scoring its sharpness using Brenner as its focus metric
5. `focusd` fits a curve through the best scores of the frame to find its peak focus and approaches it from below so backlash can't throw it off
6. `focusd` then replies to `scand`, which saves the tile progress and moves onto the next tile

<details>
  <summary>Where the time goes</summary>
**add table**
</details>


## Results
OpenFlexure's published autofocus records taking 4.1 s per autofocus (sweep method) and 14.9 s on a 7 image stack, however, their results were on real hardware and using a different sample [(Knapper et al.)](https://arxiv.org/abs/2109.06842v2), so these are only for context and not a direct head to head

All tables and plots below are generated by `make analysis`

<!-- results:start -->
<!-- Generated by tools/readme_results.py: make readme writes this block, and make readme-check fails if it is edited by hand. -->

Measurements 2 to 5 come from the batches final (done, 100 configs); finalb (done, 2 configs); final-failed (stopped, 3 configs), every CSV stamped with commit `dfe156252489ba65ae0f92c31832e27a176a22ab`, frozen in `results/matrix/final.tar.xz` ([manifest](results/matrix/MANIFEST.txt)). The priority benchmark comes from `results/bench/` (commit `1f37ccc14db17ace6593ce83c9a9883dfa93b45f`) and focusd's time per tile from `results/focusd-time/` (commit `1f37ccc14db17ace6593ce83c9a9883dfa93b45f`). The tables show pooled rows; every repeat's row is in [results/analysis/tables.md](results/analysis/tables.md).

<details>
<summary><b>Priority inheritance</b>: p95 wait per capture 0.080 ms with inheritance, 67.012 ms without, at 4 x T; without inheritance all 3 scans at 4 x T stopped at the camera-fault limit. In the benchmark, p95 wait 1.560 ms with inheritance, 20.581 ms without.</summary>

Priority benchmark (`results/bench/`; percentiles by nearest rank):

| Inheritance | requests | timeouts | median wait (ms) | p95 (ms) | p99 (ms) | max (ms) | server priority:requests |
| --- | --- | --- | --- | --- | --- | --- | --- |
| off | 1000 | 0 | 2.378 | 20.581 | 21.356 | 22.717 | 10:1000 |
| on | 1000 | 0 | 1.020 | 1.560 | 2.471 | 2.704 | 50:1000 |

Measurement 3, focusd's wait per capture under inspectd load, all repeats pooled (percentiles by numpy's linear method):

| Condition | repeats | captures | median wait (ms) | p95 (ms) | p99 (ms) | max (ms) | mean missed / sweep | mean timeouts / sweep | stopped |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| inspectd 0.5 x T, inheritance off | 3 | 4500 | 8.304 | 15.837 | 16.439 | 16.684 | 0.000 | 0.000 | – |
| inspectd 1 x T, inheritance off | 3 | 4491 | 16.130 | 31.883 | 33.091 | 33.422 | 0.447 | 0.000 | – |
| inspectd 2 x T, inheritance off | 3 | 4286 | 34.189 | 63.040 | 66.173 | 66.687 | 6.910 | 0.000 | – |
| inspectd 4 x T, inheritance off | 3 | 711 | 50.488 | 67.012 | 67.060 | 67.537 | 3.543 | 1.549 | stopped 3/3 |
| no inspectd, inheritance on | 3 | 4500 | 0.054 | 0.062 | 0.096 | 0.234 | 0.000 | 0.000 | – |
| inspectd 0.5 x T, inheritance on | 3 | 4500 | 0.020 | 0.071 | 0.126 | 0.640 | 0.000 | 0.000 | – |
| inspectd 1 x T, inheritance on | 3 | 4500 | 0.010 | 0.021 | 0.064 | 0.268 | 0.000 | 0.000 | – |
| inspectd 2 x T, inheritance on | 3 | 4500 | 0.039 | 0.088 | 0.154 | 0.612 | 0.000 | 0.000 | – |
| inspectd 4 x T, inheritance on | 3 | 4500 | 0.031 | 0.080 | 0.168 | 0.279 | 0.000 | 0.000 | – |

Sweeps left out of peak error because a frame was out of stack (they stay in every timing statistic):

| Condition | sweeps | dropped | share |
| --- | --- | --- | --- |
| inspectd 0.5 x T, inheritance off | 300 | 33 | 11.0% |
| inspectd 1 x T, inheritance off | 300 | 48 | 16.0% |
| inspectd 2 x T, inheritance off | 300 | 16 | 5.3% |
| inspectd 4 x T, inheritance off | 162 | 0 | 0.0% |
| no inspectd, inheritance on | 300 | 46 | 15.3% |
| inspectd 0.5 x T, inheritance on | 300 | 63 | 21.0% |
| inspectd 1 x T, inheritance on | 300 | 50 | 16.7% |
| inspectd 2 x T, inheritance on | 300 | 47 | 15.7% |
| inspectd 4 x T, inheritance on | 300 | 106 | 35.3% |

Stopped scans, kept as data of their config:

| Condition | repeat | seed | stopped at scan position | tiles completed | camera faults there | camera faults in the scan | superd missed pings | superd restarts | superd longest ping wait (ms) | note |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| inspectd 4 x T, inheritance off | 1 | 3082 | 20 | 19 | 6 in 631.887 ms | 24 | 0 | 0 | 133.331 | the retries used up scand's fault limit before superd's hang detection acted: superd recorded no missed ping, no kill and no restart |
| inspectd 4 x T, inheritance off | 2 | 3083 | 37 | 36 | 6 in 645.913 ms | 56 | 0 | 0 | 133.322 | the retries used up scand's fault limit before superd's hang detection acted: superd recorded no missed ping, no kill and no restart |
| inspectd 4 x T, inheritance off | 3 | 3084 | 10 | 9 | 6 in 624.854 ms | 18 | 0 | 0 | 133.359 | the retries used up scand's fault limit before superd's hang detection acted: superd recorded no missed ping, no kill and no restart |

Full tables: [measurement 3](results/analysis/tables.md#measurement-3-focusds-wait-per-capture-under-inspectd-load), [stopped scans](results/analysis/tables.md#measurement-3-stopped-scans). Plots: [wait at 2 x T](docs/images/results/m3-wait-histogram-2T.png), [missed frames against load](docs/images/results/m3-missed-vs-load.png).

**Claim (m3): MET.** p95 wait per capture, inheritance off vs on: at 2 or more load levels, the 3 off p95s all sit above the 3 on p95s. Compared: 0.500 x T: off [15.875, 15.797, 15.833] vs on [0.010, 0.071, 0.093] ms (off all above); 1.000 x T: off [31.810, 31.735, 32.107] vs on [0.020, 0.021, 0.021] ms (off all above); 2.000 x T: off [63.304, 63.066, 62.747] vs on [0.054, 0.097, 0.097] ms (off all above); 4.000 x T: off [67.008, 67.014, 67.005] vs on [0.108, 0.043, 0.092] ms (off all above). Load levels with off all above on: 4 of 4. Stopped scans count with what they recorded: inspectd 4 x T, inheritance off, stopped 3/3.

</details>

<details>
<summary><b>Time to focus and final focus error</b>: With backlash on, median time to focus 5205.771 ms for ClearSweep, 5203.299 ms for Flow B and 6370.213 ms for stop-and-go; median absolute final focus error 0.268 µm, 0.221 µm and 0.194 µm.</summary>

All repeats pooled; percentiles by numpy's linear method:

| Condition | sweeps | not ok | median time (ms) | p95 time (ms) | median frames | median abs final error (µm) | p95 abs final error (µm) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| stopgo, backlash on (6.9 um) | 60 | 0 | 6370.213 | 6868.457 | 9.000 | 0.194 | 0.378 |
| stopgo, backlash off (0 um) | 60 | 0 | 6372.397 | 6882.790 | 9.000 | 0.188 | 0.365 |
| flowb, backlash on (6.9 um) | 60 | 0 | 5203.299 | 5706.197 | 15.000 | 0.221 | 0.499 |
| flowb, backlash off (0 um) | 60 | 0 | 5202.250 | 5711.054 | 15.000 | 0.188 | 0.472 |
| clearsweep, backlash on (6.9 um) | 60 | 0 | 5205.771 | 5703.985 | 15.000 | 0.268 | 0.600 |
| clearsweep, backlash off (0 um) | 60 | 0 | 5204.100 | 5704.980 | 15.000 | 0.246 | 0.657 |

Full tables: [measurement 2](results/analysis/tables.md#measurement-2-time-to-focus-and-final-focus-error-blood-tiles).

**Claim (m2): MET.** Time to focus (every sweep, EDGE and fault sweeps included), ClearSweep vs stop-and-go, backlash on: the p95s of the 3 repeats do not overlap. Compared: ClearSweep p95s [5701.213, 5698.292, 5705.321] ms; stop-and-go p95s [6868.571, 6861.704, 6860.295] ms. Sweeps not ending ok, per repeat: ClearSweep [0, 0, 0], stop-and-go [0, 0, 0]. ClearSweep's are lower.

</details>

<details>
<summary><b>z per frame</b>: At the moderate timing setting and 100 µm/s², p95 absolute z error per frame 0.206 µm for ClearSweep, 0.656 µm for Flow B and 0.573 µm for Flow B with ramps dropped; median usable frames per sweep 300.000, 300.000 and 294.000.</summary>

All repeats pooled; z in µm:

| Condition | scored frames | median abs z error | p95 abs z error | median abs shift | median abs remainder | median usable frames / sweep |
| --- | --- | --- | --- | --- | --- | --- |
| clearsweep, 100 um/s2, timing none (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (0, 0, 0) | 9000 | 0.021 | 0.075 | 0.020 | 0.000 | 300.000 |
| flowb, 100 um/s2, timing none (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (0, 0, 0) | 9000 | 0.250 | 0.529 | 0.064 | 0.251 | 300.000 |
| flowb_ramps, 100 um/s2, timing none (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (0, 0, 0) | 8820 | 0.247 | 0.539 | 0.092 | 0.246 | 294.000 |
| clearsweep, 0 um/s2, timing moderate (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (10, 10, 2) | 8910 | 0.215 | 0.307 | 0.216 | 0.010 | 297.000 |
| clearsweep, 25 um/s2, timing moderate (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (10, 10, 2) | 9270 | 0.151 | 0.330 | 0.146 | 0.011 | 309.000 |
| clearsweep, 100 um/s2, timing moderate (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (10, 10, 2) | 9000 | 0.145 | 0.206 | 0.145 | 0.010 | 300.000 |
| flowb, 0 um/s2, timing moderate (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (10, 10, 2) | 8910 | 0.161 | 0.364 | 0.159 | 0.010 | 297.000 |
| flowb, 25 um/s2, timing moderate (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (10, 10, 2) | 9270 | 0.956 | 1.889 | 0.190 | 0.956 | 309.000 |
| flowb, 100 um/s2, timing moderate (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (10, 10, 2) | 9000 | 0.262 | 0.656 | 0.155 | 0.249 | 300.000 |
| flowb_ramps, 0 um/s2, timing moderate (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (10, 10, 2) | 8910 | 0.139 | 0.335 | 0.137 | 0.010 | 297.000 |
| flowb_ramps, 25 um/s2, timing moderate (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (10, 10, 2) | 8562 | 0.924 | 1.806 | 0.101 | 0.923 | 285.000 |
| flowb_ramps, 100 um/s2, timing moderate (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (10, 10, 2) | 8826 | 0.250 | 0.573 | 0.120 | 0.249 | 294.000 |
| clearsweep, 100 um/s2, timing large (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (30, 30, 5) | 9000 | 0.529 | 0.611 | 0.531 | 0.026 | 300.000 |
| flowb, 100 um/s2, timing large (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (30, 30, 5) | 9000 | 0.560 | 1.028 | 0.570 | 0.251 | 300.000 |
| flowb_ramps, 100 um/s2, timing large (cmd_delay_ms, ts_offset_ms, ts_jitter_ms) = (30, 30, 5) | 8848 | 0.490 | 0.950 | 0.503 | 0.249 | 295.000 |

Full tables: [measurement 4](results/analysis/tables.md#measurement-4-z-error-and-usable-frames-zea). Plots: [z error by method](docs/images/results/m4-z-error.png).

**Claim (m4): MET.** z error at the moderate timing setting and 100 um/s2, ClearSweep vs plain Flow B, on the p95 of the total absolute per-frame z error (shift plus remainder): ClearSweep's 3 p95s all sit below Flow B's. Compared: ClearSweep [0.181, 0.211, 0.167]; plain Flow B [0.595, 0.548, 0.754].

**Claim (m4): MET.** Usable frames per sweep at the moderate timing setting and 100 um/s2, ClearSweep vs ramps-dropped: ClearSweep's 3 medians all sit above. Compared: ClearSweep [300.000, 300.000, 300.000]; ramps-dropped [294.000, 294.000, 294.000].

</details>

<details>
<summary><b>Recovery from faults</b>: Median time from fault to resume 423.976 ms after a crash, 2182.373 ms after a hang before receive and 2276.106 ms after a hang while holding a request; 0 tiles lost over 15 runs.</summary>

All runs pooled:

| Condition | runs | faults | resumes | median time to resume (ms) | max time to resume (ms) | tiles lost | fault repeats | EDGE retries |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| fault crash | 5 | 5 | 5 | 423.976 | 428.951 | 0 | 5 | 0 |
| fault hang_before | 5 | 5 | 5 | 2182.373 | 2259.339 | 0 | 5 | 0 |
| fault hang_holding | 5 | 5 | 5 | 2276.106 | 2301.115 | 0 | 5 | 0 |

Full tables: [measurement 5](results/analysis/tables.md#measurement-5-recovery-from-camera-faults). Plots: [time to resume](docs/images/results/m5-time-to-resume.png).

**Claim (m5): MET.** Every run finishes with 0 lost tiles, one resume and exactly 1 fault repeat per fault, at the faulted scan position, for each of crash, hang before receive and hang while holding a request. Compared: crash: lost [0, 0, 0, 0, 0], faults [1, 1, 1, 1, 1], resumes [1, 1, 1, 1, 1], fault repeats [1, 1, 1, 1, 1], of them not at the faulted position [0, 0, 0, 0, 0] (0 runs fail); hang_before: lost [0, 0, 0, 0, 0], faults [1, 1, 1, 1, 1], resumes [1, 1, 1, 1, 1], fault repeats [1, 1, 1, 1, 1], of them not at the faulted position [0, 0, 0, 0, 0] (0 runs fail); hang_holding: lost [0, 0, 0, 0, 0], faults [1, 1, 1, 1, 1], resumes [1, 1, 1, 1, 1], fault repeats [1, 1, 1, 1, 1], of them not at the faulted position [0, 0, 0, 0, 0] (0 runs fail).

</details>

<details>
<summary><b>Where the time per tile goes</b>: Median time per tile, including the move to the next tile, with backlash on: ClearSweep 6102.751 ms (take-up moves 38.3%, sweep 8.2%, final approach 38.5%, XY move 16.4%); Flow B 6099.179 ms (take-up moves 38.3%, sweep 8.2%, final approach 38.6%, XY move 16.4%); stop-and-go 7270.076 ms (take-up moves 32.0%, sweep 23.0%, final approach 32.6%, XY move 13.8%). Each share is the median of that step over the median tile, so the shares need not add up to 100%.</summary>

Median ms per tile and its share of the median total, all repeats pooled; tiles = sweeps that ended ok. Each step's definition is in the full table's note.

| Condition | tiles | XY move | take-up down | take-up up | sweep | final approach down | final approach up | the rest | total |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| stopgo, backlash on (6.9 um) | 60 | 1000.739 (13.8%) | 1225.868 (16.9%) | 1100.000 (15.1%) | 1674.115 (23.0%) | 1270.841 (17.5%) | 1100.000 (15.1%) | 2.254 (0.0%) | 7270.076 (100.0%) |
| stopgo, backlash off (0 um) | 60 | 1000.694 (13.7%) | 1225.809 (16.8%) | 1100.000 (15.1%) | 1672.385 (23.0%) | 1270.841 (17.4%) | 1100.000 (15.1%) | 2.296 (0.0%) | 7284.959 (100.0%) |
| flowb, backlash on (6.9 um) | 60 | 1000.726 (16.4%) | 1233.825 (20.2%) | 1100.000 (18.0%) | 500.000 (8.2%) | 1256.430 (20.6%) | 1100.000 (18.0%) | 4.393 (0.1%) | 6099.179 (100.0%) |
| flowb, backlash off (0 um) | 60 | 1000.834 (16.4%) | 1234.004 (20.2%) | 1100.000 (18.0%) | 500.000 (8.2%) | 1255.372 (20.6%) | 1100.000 (18.0%) | 4.324 (0.1%) | 6102.680 (100.0%) |
| clearsweep, backlash on (6.9 um) | 60 | 1000.836 (16.4%) | 1238.691 (20.3%) | 1100.000 (18.0%) | 500.000 (8.2%) | 1251.093 (20.5%) | 1100.000 (18.0%) | 4.511 (0.1%) | 6102.751 (100.0%) |
| clearsweep, backlash off (0 um) | 60 | 1000.581 (16.4%) | 1236.216 (20.3%) | 1100.000 (18.0%) | 500.000 (8.2%) | 1248.262 (20.5%) | 1100.000 (18.0%) | 4.472 (0.1%) | 6102.441 (100.0%) |

Full tables: [time per tile](results/analysis/tables.md#measurement-2-where-the-time-per-tile-goes). Plots: [time per tile](docs/images/results/m2-time-per-tile.png).

</details>

<details>
<summary><b>focusd's time per tile per method</b>: focusd's median time per tile, from request to reply, without the move to the next tile: 5.267 s for ClearSweep, 5.282 s for Flow B, 5.293 s for Flow B with ramps dropped and 6.438 s for stop-and-go, 10 tiles each.</summary>

One request per method per tile, from focusd's request to its reply (the XY move is not in it); percentiles by nearest rank:

| Method | tiles | ok | median (s) | p95 (s) | max (s) | median frames |
| --- | --- | --- | --- | --- | --- | --- |
| ClearSweep | 10 | 10 | 5.267 | 5.358 | 5.358 | 15 |
| Flow B | 10 | 10 | 5.282 | 5.315 | 5.315 | 15 |
| Flow B with ramps dropped | 10 | 10 | 5.293 | 5.339 | 5.339 | 15 |
| stop-and-go | 10 | 10 | 6.438 | 6.480 | 6.480 | 9 |

Source: `results/focusd-time/` (`make focusd-time-summary`).

</details>
<!-- results:end -->


## Limits
- The stage and `inspectd` AI load are simulated but the images used aare real OpenFlexure focal stacks
- Tested focus accuracy results are limited by the dataset's plane spacing (0.5 µm for blood samples and 1 µm for zea), so differences smaller than one plane can't be shown
- QNX guest runs in QEMU and not on real hardware
- Each frame's position estimate trusts the stage follows its plan since the simulation measures how far off it is when commands are delayed and timestamps jitter
  - On real hardware without encoders that estimate couldn't be checked independently
- A few smaller helper functions are still copied across programs rather than being merged and shared
-  `secpol` only runs on the separate security policy guest and the measurements are currently taken on the guets without it

# Getting Started
## Prerequisites
- [OpenFlexure autofocus dataset](https://doi.org/10.15125/BATH-01063): `tile_example.zip`, `zea.zip` and `USAF.zip` (~4.5 GB)
- Linux on x86-64 with KVM and user access to `/dev/kvm` 
  - Tested on Ubuntu 24.04 with QEMU KVM. Other Linux distros with KVM should work but are untested
  - Windows and macOS are untested
- QNX SDP 8.0
  - Expected at `~/qnx800`
```bash
QNX_SDP=/path/to/qnx800 make qnx # if not at ~/qnx800
# or for the whole terminal session
export QNX_SDP=/path/to/qnx800
```
- Host packages - these are Ubuntu names, other distros may have different names
```bash
sudo apt install build-essential git make qemu-system-x86 python3 python3-numpy python3-pil python3-matplotlib
```


## Installation
``` bash
git clone https://github.com/Onafuwadav/clearsweep.git
cd clearsweep
mkdir -p data/raw   # put tile_example.zip, zea.zip and USAF.zip in here
python3 tools/convert.py --raw data/raw --out data/frames  # writes frames from zips
make                # Host libraries and tests
make qnx            # Compile QNX programs
make image          # Builds QEMU guest disk
```

# Usage
```bash
make guest-start         # Start the QNX guest
make deploy-frames       # Copy the frames into the guest
make demo                # 20-tile demo scan with httpd; open http://127.0.0.1:8080
make demo FAULT=crash    # Same demo, with a camera crash at tile 10
make demo-stop           # End demo
make guest-stop          # End QNX guest
```
New to QNX? [codelab/README.md](codelab/README.md) is a half-hour tutorial on message passing, priority inversion, inheritance and deadlines, run in the guest with `make codelab-all` and no dataset.

Measurements and analysis:
```bash
make run-info            # Record build & guest settings 
make matrix-dry          # 1 sweep per config checking everything runs
make matrix BATCH=<name> # Full measurement runs, unattended (about 14 hours)
make analysis RESULTS=<folder of runs>   # Tables, plots and checks: build/analysis/
```

Security policy (separate guest, ports 10023 & 8081):
```bash
make image-secpol MODE=secure
make secpol-start
make secpol-test         # shows the kernel refusing each forbidden access
make secpol-stop
```
## Testing
```bash
make test                # Host C tests, Python test & results format check
make qnx-test            # QNX tests in the guest
make scan-test           # Full scans with crash, hang, resume and drift
make httpd-test          # Tests all httpd endpoints and refusals
make m1-check            # Rebuilds committed result, compares with current results/
```

# Future work
The real OpenFlexure stage has no encoders so it was not implemented in this project but:
- Most of ClearSweep's z error is a constant shift per sweep caused by command and timestamp delays. On a stage with encoders the stage's plan could be corrected with its measured position removing most if not all of this


# Acknowledgements
Knapper, J., 2021. Dataset for Fast, high precision autofocus on a motorised microscope: Automating blood sample imaging on the OpenFlexure Microscope. Bath: University of Bath Research Data Archive. Available from: https://doi.org/10.15125/BATH-01063. (University of Bath, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/))
- Images converted from the original JPEGs to raw frames by tools/convert.py; not included in this repository.
