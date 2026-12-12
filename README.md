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
