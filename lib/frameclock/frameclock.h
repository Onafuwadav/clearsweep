// camd's frame clock as arithmetic: seed and frame k -> exposure time and timestamp (ns).

#ifndef CLEARSWEEP_FRAMECLOCK_H
#define CLEARSWEEP_FRAMECLOCK_H

#include <stdint.h>

// Takes fps (1 to 1000), returns the frame period in ns rounded to the nearest ns (33,333,333 for
// 30); 0 for any other fps.
int64_t frameclock_period_ns(int64_t fps);

// Takes t0, the period and now (ns), returns the newest frame exposed by now, floor((now - t0) /
// period). Returns -1 if now is before t0 or the period is not above 0.
int64_t frameclock_frame_at(int64_t t0, int64_t period, int64_t now);

// Returns frame k's true exposure time in ns, t0 + k * period.
int64_t frameclock_t_k(int64_t t0, int64_t period, int64_t k);

// Takes the seed, k and the jitter size (ns), returns frame k's jitter in whole ns, even over
// [-jitter_ns, +jitter_ns]; every client and every rerun gets the same value. 0 if jitter_ns <= 0.
int64_t frameclock_jitter_ns(uint64_t seed, int64_t k, int64_t jitter_ns);

// Returns the frames missed between a client's previous frame prev_k and k, k - prev_k - 1; 0 with
// no previous frame (have_prev = 0) or when k is not past prev_k.
int64_t frameclock_missed(int have_prev, int64_t prev_k, int64_t k);

#endif
