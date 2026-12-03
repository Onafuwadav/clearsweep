# Camera frame rate, stage speed and acceleration, µm per step

Facts for the frame period T, the stage's z motion and the step size, each with its source.
Inferences are marked **inference** and guesses **guess**. Nothing here was measured on a real
microscope.

Shorthand used below:

- **v3 server**: <https://gitlab.com/openflexure/openflexure-microscope-server>, tag
  `v3.0.0-beta1`, commit `4aa9ef70403b5e6fd9cd71712f937700947c2609`. Paths are under
  `src/openflexure_microscope_server/things/`.
- **Firmware**: <https://gitlab.com/openflexure/sangaboard/sangaboard-firmware>, branch `master`,
  commit `1657c416980ec0e3510ae2ccdd28f8757d993878` (2025-08-19). It builds for Arduino Uno, Nano,
  Leonardo, Blue Pill, ESP32 and Raspberry Pi Pico (`platformio.ini`).
- **pysangaboard**: the `sangaboard` Python package, version 0.4.1 from PyPI, the version the v3
  server asks for (`pyproject.toml` line 22 of the v3 server).
- **Paper**: Knapper et al., J. Microsc. 285 (2022) 29–39, read as arXiv:2109.06842v2 (see
  `stop-and-go.md`).

## 1. Camera frame rate in the v3 server

### What the v3 server sets

- The v3 server never sets a frame rate itself. A search of the tag for frame rate, fps and
  frame duration settings finds only a frame-rate *monitor* (`camera/__init__.py` lines 532–633,
  added by merge request !583). It reports the rate but does not set it.
- The default camera is the Pi Camera v2 (`ofm_config_full.json` line 3, class `PiCameraV2`).
- The stream configuration is built with Picamera2's video configuration
  (`camera/picamera.py` lines 461–466). The controls the server passes (`camera/picamera.py`
  lines 304–315) are exposure, gain, colour and image settings. They do not include a frame
  duration.
- **Picamera2's default**: the v3 server asks for Picamera2 0.3.27 (`pyproject.toml` line 51).
  In that version, the video configuration sets the frame duration limits to 33,333 µs minimum
  and 33,333 µs maximum unless the caller overrides them (`picamera2/picamera2.py` lines
  798–800, in the 0.3.27 source package from PyPI). That is a request for 30 frames per second.
- **The sensor mode the v3 server asks for**: the Pi Camera v2's "default" streaming mode asks
  for sensor mode 3280 × 2464 at 10 bits (`camera/picamera.py` lines 984–987), with a 820 × 616
  main stream and a 320 × 240 low-resolution stream. The autofocus uses the low-resolution
  stream (see `flowb-method.md`).
- **That sensor mode's limit**: the Raspberry Pi camera documentation lists the IMX219 (Pi Camera
  v2) mode 3280 × 2464 at 21.19 fps maximum, and the IMX477 (HQ camera) mode 4056 × 3040 at
  10.00 fps
  ([camera software, "list-cameras"](https://www.raspberrypi.com/documentation/computers/camera_software.html#list-cameras);
  source file `documentation/asciidoc/accessories/camera/rpicam-options-common.adoc` lines
  41–54 in <https://github.com/raspberrypi/documentation>, commit `dca9d9ce`, 2026-12-02).

### Does v3 agree with 30 frames per second?

- **Inference, not measured:** no. The v3 server asks for 30 fps, but in its default mode on the
  Pi Camera v2 the sensor cannot go faster than 21.19 fps. So the stream would run at about
  21 fps at most, a frame period of at least about 47 ms (1 ÷ 21.19 s). A long exposure would
  slow it further. On the HQ camera's default mode the limit is 10 fps.
- This rests on the assumption that libcamera's limit for the mode applies in this
  configuration. It has not been checked on hardware. The v3 frame-rate monitor above would
  settle it on a real microscope.

### The v2-era server, for comparison

- The plan's 30 fps comes from merge request !106 on the server repository (`docs/plan.md`,
  "The frame period T is 1/30 s"). That merge request was not re-read for this note.
- At tag `v2.11.0` (commit `ac454237`), `openflexure_microscope/camera/pi.py` line 91 sets the
  stream resolution to 832 × 624. The frame rate is not set in that file.

## 2. Sangaboard z speed and acceleration

### Maximum speed

- The firmware keeps one "minimum step delay" for all motors, in microseconds. If none is saved
  on the board, it sets 1000 µs and saves it (`src/modules/stage/stage.cpp` lines 56–61).
  There is no separate z setting: every move runs its longest axis at this delay
  (`stage.cpp` lines 106–143).
- pysangaboard's help text for this value says the delay in µs and the maximum speed in steps
  per second are reciprocals: one million divided by either gives the other
  (`sangaboard/sangaboard.py` lines 90–100).
- So the default maximum speed is 1,000,000 ÷ 1000 = **1000 steps per second**. With 0.05 µm per
  step (section 3) that is **50 µm/s** (arithmetic on sourced values).
- It can be changed with the serial command `dt` (or `min_step_delay`) and is kept in the board's
  EEPROM (`stage.cpp` lines 291–307 and 398–399; `src/modules/help/help.cpp` line 47). A board
  someone has changed may run at a different speed.
- The v3 server reads the step delay once, when it connects (`stage/sangaboard.py` lines 60–62).
  It uses it only to estimate move durations (lines 185–189). A comment there notes that the
  estimate does not ask the board what speed it is actually set to.
- The header comment of the firmware's motor driver says it runs four-wire unipolar motors by
  half-stepping (`src/modules/stage/StepperF_alt.cpp` line 4). The paper's step size is per half-step
  (section 3). **Inference:** one "step" in reported positions is one half-step.

### Acceleration

- The firmware has one "ramp time", in microseconds. If none is saved, it sets **0** and saves it
  (`stage.cpp` lines 62–67).
- **With ramp time 0 there is no acceleration control:** pysangaboard's help text says that a
  ramp time of zero makes the motor start at full speed, with acceleration left uncontrolled
  (`sangaboard/sangaboard.py` lines 102–115). In the firmware's move loop, a ramp time of 0 means
  steps are timed at the full rate from the first step (`stage.cpp` lines 157–180).
- **With ramp time R > 0** (`stage.cpp` lines 157–180, and the pysangaboard description): the
  motor speeds up at a constant acceleration for R µs until it reaches full speed, runs at full
  speed, then slows down at the same constant rate. A move too short to reach full speed speeds
  up and then slows down at the same acceleration. The acceleration is full speed ÷ R. For
  example, at 1000 steps/s and R = 0.1 s it would be 10,000 steps/s², or 500 µm/s². That example
  R is a **guess**, used only to show the arithmetic.
- The v3 server never sets the ramp time (no match for it in the tag's server code). The paper
  says nothing about speed or acceleration.
- **The z axis's physical acceleration: not found.** The firmware default commands an instant
  start at full speed. How fast the motor, gears and flexure actually reach that speed is not
  stated in any source read.
- **Assumption: the boards that took the dataset ran with these firmware defaults** (1000 µs step
  delay, ramp time 0). Nothing records which firmware or settings they had. What the firmware
  history shows:
  - The dataset's zip entries are dated 2021-07-13 to 2021-09-14 (file dates inside
    `tile_example.zip`; they may be copy dates, not capture dates).
  - The firmware above starts at commit `2f78522` (2021-05-21), and both defaults are in that
    first commit. A search of its history finds no later commit that changes either line.
  - Its README calls it a rewrite of the original Arduino code in
    <https://gitlab.com/bath_open_instrumentation_group/sangaboard> (`arduino_code/`). There,
    read at commit `f6f854e3` (2021-08-20), `arduino_code/sangaboard/sangaboard.ino` lines
    137–143 set the same two defaults. The 1000 µs default dates from 2017-06-19 (commit
    `da8f428`), and the file was last changed on 2020-06-04 (commit `7fc6b4a`).
  - Neither the v2-era server (tag `v2.11.0`) nor the smart-stack code sets the step delay or
    the ramp time (searched; no match).
  - So both firmware lines shipped the same defaults over the dataset's dates. A board whose
    owner changed either value by serial command keeps the changed value in EEPROM, and that
    cannot be ruled out.
- **Where I looked:** the firmware (`stage.cpp`, `stage.h`, `help.cpp`, `config.h`, `boards.h`),
  pysangaboard 0.4.1, the v3 server's stage code (`stage/__init__.py`, `stage/sangaboard.py`,
  `stage/dummy.py`), the paper, and the z-step-measurements repository (section 3).

## 3. µm per step in z

### The measurement repository

- <https://gitlab.com/jaknapper/z-step-measurements>, commit
  `f7a3ffd77b54ffeda58b6761175a62a14fc705fc` (2021-08-11), notebook
  `z_dist_measure/z_measure.ipynb`. Cell numbers below count from 0.
- **Result stored in the notebook:** an average step size of 50.06 nm with an uncertainty of
  1.51 nm (cell 9 output). The notebook's opening text rounds this to 50 nm with an uncertainty
  of 2 nm (cell 0).
- **Agrees with the paper:** "the z axis mechanism has a greater resolution of 50 ± 2 nm per
  half-step" (paper, Section 4, p. 7; also the captions of Figures 3 and 5).

### How it was worked out (cells 0, 4, 6–9)

1. Five precision coverslips, each marked with whiteboard pen, were stacked on the objective. Each
   inked interface gives a sharp feature at a known height (cell 0).
2. 20 times over, the stage moved up 300 steps to take up backlash, then swept up 20,000 steps
   while recording JPEG size. It then moved down 300 steps and swept down 20,000 steps the same
   way (cell 4).
3. Each frame's z came from straight-line interpolation between the stage readings, with the
   first 5 frames of each sweep dropped for backlash (cell 3). This is the same two-point method
   as `flowb-method.md`.
4. In each sweep, the JPEG-size peaks were found (one per pen-marked interface), and the gap in
   steps between neighbouring peaks was taken (cell 6).
5. Each gap was turned into a step size: coverslip thickness ÷ (1.5 × gap in steps). The 1.5 is
   the glass's refractive index, used as a correction factor (cell 6). The thickness used is 170 µm; the code comment says
   "170 nm", but its arithmetic multiplies 170 by 1000 to get nanometres, which only fits 170 µm
   (cell 6). The 170 ± 5 µm tolerance is the distributor's (cell 9).
6. Sweeps with more than 4 gaps were dropped (cell 7). The mean step size for each of the 4 gaps
   was 47.25, 50.87, 50.62 and 51.49 nm. The overall mean was 50.06 nm, with a standard deviation
   of 4.07 nm (cell 8 output).
7. The uncertainty combines the standard error of the peak gaps with the 5/170 thickness
   tolerance: ± 1.51 nm (cell 9).

### What was not done

- The notebook was not re-run: its measurement needs a microscope, and its saved data
  (`z_data.npy`) is a pickled file, which was not loaded. The numbers above are the outputs stored
  in the notebook.
- The measurement is from one microscope in 2021. That it applies to the microscopes that took the
  dataset is an **assumption**. Both are OpenFlexure z actuators of the same design period.

### Compared with the plan

The plan assumes about 0.05 µm per step (`docs/plan.md`, "Data: which stack does which job"). The
sources give 0.050 µm ± 0.002 µm per step. They agree.
