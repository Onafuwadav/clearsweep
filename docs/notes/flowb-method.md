# Flow B: how OpenFlexure v3's sweep autofocus works

A plain-word description of OpenFlexure's v3 "fast autofocus", written so that a later Builder can
write Flow B from this note alone. No OpenFlexure code is reproduced here, not even one line:
the server is GPL and ClearSweep is written from scratch.

## What was read

- Repository: <https://gitlab.com/openflexure/openflexure-microscope-server>
- Tag `v3.0.0-beta1`, commit `4aa9ef70403b5e6fd9cd71712f937700947c2609` (2026-08-24).
- File: `src/openflexure_microscope_server/things/autofocus.py` at that tag.
  Link: <https://gitlab.com/openflexure/openflexure-microscope-server/-/blob/v3.0.0-beta1/src/openflexure_microscope_server/things/autofocus.py>
- The tip of the `v3` branch on 2026-12-03 (commit `072f9fbb`) differs from the tag in this file
  only in two import lines, so this description holds for both.
- Supporting files at the same tag, read only for the facts named below:
  `things/stage/__init__.py`, `things/stage/sangaboard.py`, `things/camera/picamera.py`,
  `things/scan_workflows.py` (all under `src/openflexure_microscope_server/`).

Line numbers below refer to the tag.

## The idea in one paragraph

The stage sweeps the objective through focus in one continuous move while the camera streams
frames. The server writes down the clock time and the stage's reported z once just before the
move and once just after it. Every frame that arrived between those two times gets a z by
drawing a straight line between the two (time, z) readings and reading off the frame's time.
The frame with the highest sharpness score wins; there is no curve fit. The stage then goes back
below the sweep and comes up to that z, so the last move is always upward.

## Step by step

Source: the fast autofocus action, `autofocus.py` lines 490–538; the move-and-record helper,
lines 382–408; the frame-to-z step, lines 410–443; the peak pick, lines 445–453.

1. **Start recording frames.** A background task starts listening to the camera's low-resolution
   MJPEG stream (lines 345–371). For every new frame it stores the frame's timestamp and its
   sharpness score. Recording carries on, untouched, through every move below until the action
   ends.
2. **Move to the bottom of the sweep.** With the default start, "centre", the stage makes one
   relative move down by half the sweep range (lines 523–525). This move goes through the same
   record-time-and-position helper as the sweep, so it also leaves a pair of readings, but those
   are not used for the peak.
3. **Sweep up.** The stage makes one relative move up by the full sweep range (lines 526–530).
   Around this one move the helper (lines 393–402) does exactly four things, in this order:
   - reads the computer's wall-clock time;
   - reads the stage's reported position;
   - makes the move and waits for it to finish (it blocks until the motor board says it has
     stopped; see "When the end reading is taken" below);
   - reads the wall-clock time again, then the reported position again.
   So there are exactly two (time, z) readings for the sweep: one before, one after. Nothing is
   read during the move.
4. **Pick the frames that belong to the sweep** (lines 427–441). The frames kept run from the
   first frame whose timestamp is later than the "before" time, up to but not including the first
   frame whose timestamp is later than the "after" time. If no frame is later than the "after"
   time, every frame from the start index to the end of the recording is kept (lines 438–440).
   If no frame is later than the "before" time, the action stops with an error saying the
   camera produced no frames while the stage moved (lines 430–436, 448–452).
5. **Give each kept frame a z** (line 442): straight-line interpolation between the two readings,
   (before time, before z) and (after time, after z), at the frame's timestamp. A frame
   timestamp outside the two times would be clamped to the nearer end z, but step 4 already keeps
   only frames between them, apart from the fallback case.
6. **Pick the peak** (lines 445–453): the z of the single frame with the highest sharpness score.
   Ties go to the earliest such frame. There is no parabola or other fit and no threshold.
7. **Return to the peak from below** (lines 533–536). The stage moves down by the full sweep
   range, back to the bottom, then up by (peak z minus the z reported after that move down). The
   final approach is therefore always upward.
8. The action returns all the recorded arrays (frame times, scores, stage times, stage positions).

## Timing details that matter for Flow B

- **Two different clocks are compared.** The stage readings use the computer's wall-clock time
  (lines 394 and 401). The frame timestamps come from the camera encoder's own timestamp for the
  frame, turned into wall-clock time by adding the current gap between the wall clock and the
  monotonic clock, worked out afresh for each frame (`camera/picamera.py` lines 88–109). So a
  frame's timestamp is the camera's time for the frame, not the time the server handled it.
- **When the "before" reading is taken.** Just before the move command is sent. The reported z
  at that moment is the stage's stored position from the end of the previous move
  (`stage/__init__.py` lines 145–148; it is refreshed after each move, `stage/sangaboard.py`
  lines 217–219).
- **When the end reading is taken.** The sweep is sent with cancellation blocked, which makes
  the server ask the board to say when it has stopped and wait for that message
  (`stage/sangaboard.py` lines 191–219). Then it reads the position back from the board. The
  "after" time is read only after all of this, so it is later than the real stop by the serial
  round trip and the position query. Frames taken in that gap are kept and given a z as if the
  stage were still moving.
- **Reported z is the step count, not the true height.** It comes from the motor board's step
  counter (`stage/sangaboard.py` lines 119–127). Backlash and drift are invisible to it.
- **The speed is not set by the autofocus.** The sweep is one plain relative move, so it runs at
  whatever maximum speed the motor board is set to. See `camera-and-stage.md` for the board's
  default speed and its acceleration setting.
- **No backlash correction is applied** to any of the four moves of the fast autofocus: they go
  through the plain move path, not the backlash-corrected one (`stage/__init__.py` lines
  262–281). The move down in step 2, before the upward sweep, does reverse direction, so the
  first part of the sweep can be spent taking up backlash. Nothing in the method allows for this.

## Sharpness score

- Default: the size in bytes of each frame of the low-resolution MJPEG stream (lines 353–355).
  An option uses the camera's built-in focus figure of merit instead (lines 357–359).
- On the Pi Camera v2, the low-resolution stream is 320 × 240 (`camera/picamera.py` line 985).
- ClearSweep does not use JPEG size (see `decisions.md`, "Colour copy of the frames"). Flow B uses
  the same focus metric as Flow A, so the comparison is about z, not about the metric.

## Defaults

| What | Default | Source |
| --- | --- | --- |
| Sweep range of the fast autofocus action | 2000 steps | `autofocus.py` line 493 |
| Start of the sweep | "centre": half the range below the current z | `autofocus.py` lines 494, 524–525 |
| Sweep range used by the scan workflows (their autofocus setting) | 1000 steps, allowed 400 to 3000 | `scan_workflows.py` line 228 |
| Sweep speed | not set by the autofocus; the board's maximum speed | `autofocus.py` lines 526–530; see `camera-and-stage.md` |
| Sharpness score | JPEG size of the low-resolution stream | `autofocus.py` lines 52, 495 |

In µm, using 0.05 µm per step (see `camera-and-stage.md`): 2000 steps is about 100 µm and 1000
steps about 50 µm. This is arithmetic on the two sourced values, not a separate source.

## The looping variant (for reference only)

`autofocus.py` lines 575–646. The scan workflows call this one before a scan starts
(`scan_workflows.py` lines 608–610 and 795–797). It repeats the same sweep, at most 10 times. Each
time it moves to the bottom with backlash correction, sweeps up, picks the highest-scoring frame
the same way, and moves to it with backlash correction. It stops when that z lies in the middle
three fifths of the z values seen in the sweep (lines 631–643); after 10 tries it gives up with
an error. Flow B models the single fast autofocus above, not this loop.

## What this means for ClearSweep's Flow B (as the plan describes it)

These are matches between this note and `docs/plan.md`, "Flow B", not new design:

- Two readings of time and reported z, one before and one after the sweep, and straight-line
  interpolation between them at each frame's timestamp. This matches the v3 code.
- Peak = the highest-scoring frame, with no fit. The plan's Flow B says only "the same as Flow A,
  except" the z readings. Flow A fits a parabola. Whether Flow B keeps Flow A's fit or uses
  OpenFlexure's plain highest frame is a difference for the owner to settle; it is listed in the
  handoff.
- Final approach from below, after going back to the bottom of the sweep. This matches Flow A
  step 8 in spirit, but OpenFlexure goes back down the whole sweep range first.
