/*
 * frameclock.h: camd's frame clock as plain arithmetic. No QNX calls, no clock reads: every
 * function takes the times it needs, so it builds and is tested on the Ubuntu host
 * (tests/test_frameclock.c).
 *
 * docs/plan.md, "camd runs a frame clock and knows nothing about position": frame k is exposed
 * at t_k = t0 + k x T, whatever the software is doing. There is no ticking thread: like
 * staged's motion plan, the frame at any instant is a formula of time.
 *
 * "The camera and the stage do not share a perfect clock": each frame's timestamp is t_k plus a
 * fixed offset plus a seeded random jitter (camd.ts_offset_ms, camd.ts_jitter_ms; decisions.md:
 * "Jitter is uniform within +- that size, seeded"). The jitter is a function of the run's seed
 * and the frame number only, so every client asking for frame k gets the same timestamp, and
 * a rerun with the same seed gets the same timestamps.
 *
 * Times are ns (int64_t, CLOCK_MONOTONIC in the guest).
 */
#ifndef CLEARSWEEP_FRAMECLOCK_H
#define CLEARSWEEP_FRAMECLOCK_H

#include <stdint.h>

/* T for fps frames per second: 1e9 / fps rounded to the nearest whole ns (33,333,333 ns for
 * 30). fps must be 1 to 1000; anything else gives 0. */
int64_t frameclock_period_ns(int64_t fps);

/* The newest frame exposed at time now: floor((now - t0) / period). -1 if now is before t0 or
 * period is not above 0. */
int64_t frameclock_frame_at(int64_t t0, int64_t period, int64_t now);

/* Frame k's true exposure time: t0 + k x period. */
int64_t frameclock_t_k(int64_t t0, int64_t period, int64_t k);

/*
 * Frame k's jitter: a whole number of ns, evenly spread over [-jitter_ns, +jitter_ns], drawn
 * from the run's seed and k alone. 0 if jitter_ns is 0 (or below).
 * How: the (k+1)-th number of lib/motion's splitmix64 sequence, started from the seed mixed
 * with a fixed constant (so it is a different sequence from staged's drift draw, which starts
 * from the seed itself), scaled to the range.
 */
int64_t frameclock_jitter_ns(uint64_t seed, int64_t k, int64_t jitter_ns);

/* Frames a client missed between its previous frame prev_k and this one, k: k - prev_k - 1,
 * or 0 when it has no previous frame (have_prev = 0) or k is not past prev_k. */
int64_t frameclock_missed(int have_prev, int64_t prev_k, int64_t k);

#endif /* CLEARSWEEP_FRAMECLOCK_H */
