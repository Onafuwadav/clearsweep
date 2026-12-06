/*
 * frameclock.c: camd's frame clock as plain arithmetic. See frameclock.h.
 * No QNX calls; builds and is tested on the Ubuntu host.
 */
#include "frameclock.h"

#include <math.h>

#include "../motion/motion.h"

/* Mixed into the seed so the jitter sequence is not staged's drift sequence (the first 64
 * bits of the fractional part of sqrt(2), a constant with no structure). */
#define JITTER_STREAM UINT64_C(0x6A09E667F3BCC908)
/* splitmix64's step: lib/motion's motion_splitmix64() adds this before each output. */
#define SPLITMIX_STEP UINT64_C(0x9E3779B97F4A7C15)

int64_t frameclock_period_ns(int64_t fps)
{
    if (fps < 1 || fps > 1000)
        return 0;
    return (int64_t)llround(1e9 / (double)fps);
}

int64_t frameclock_frame_at(int64_t t0, int64_t period, int64_t now)
{
    if (period <= 0 || now < t0)
        return -1;
    return (now - t0) / period;   /* both non-negative, so this is the floor */
}

int64_t frameclock_t_k(int64_t t0, int64_t period, int64_t k)
{
    return t0 + k * period;
}

int64_t frameclock_jitter_ns(uint64_t seed, int64_t k, int64_t jitter_ns)
{
    if (jitter_ns <= 0)
        return 0;
    /* Start the sequence k steps along, so this is its (k+1)-th output, computed directly. */
    uint64_t state = (seed ^ JITTER_STREAM) + (uint64_t)k * SPLITMIX_STEP;
    uint64_t x = motion_splitmix64(&state);
    /* Top 53 bits as a fraction u in [0, 1); then floor(u x (2J + 1)) is an even draw from the
     * 2J + 1 whole numbers 0 .. 2J. Subtract J for -J .. +J. */
    double u = (double)(x >> 11) * (1.0 / 9007199254740992.0);   /* 2^53 */
    int64_t span = 2 * jitter_ns + 1;
    int64_t v = (int64_t)floor(u * (double)span);
    if (v >= span)   /* cannot happen for J below 2^51; kept so the range holds whatever J */
        v = span - 1;
    return v - jitter_ns;
}

int64_t frameclock_missed(int have_prev, int64_t prev_k, int64_t k)
{
    if (!have_prev || k <= prev_k)
        return 0;
    return k - prev_k - 1;
}
