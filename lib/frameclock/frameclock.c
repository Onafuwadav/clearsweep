// camd's frame clock as plain arithmetic, the same on the host and in QNX
#include "frameclock.h"

#include <math.h>

#include "../motion/motion.h"

// Mixed into the seed so the jitter sequence differs from staged's drift draw: the first 64 bits
// of sqrt(2)'s fraction, a constant with no structure.
#define JITTER_STREAM UINT64_C(0x6A09E667F3BCC908)
// splitmix64's increment, as motion_splitmix64() adds before each output.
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
    // Both non-negative, so this is the floor
    return (now - t0) / period;
}

int64_t frameclock_t_k(int64_t t0, int64_t period, int64_t k)
{
    return t0 + k * period;
}

int64_t frameclock_jitter_ns(uint64_t seed, int64_t k, int64_t jitter_ns)
{
    if (jitter_ns <= 0)
        return 0;
    // Start k steps along, so this is the sequence's (k+1)-th output without stepping through it.
    uint64_t state = (seed ^ JITTER_STREAM) + (uint64_t)k * SPLITMIX_STEP;
    uint64_t x = motion_splitmix64(&state);
    // Top 53 bits as u in [0, 1) (2^53 below); floor(u * (2J + 1)) - J is then even over -J .. +J.
    double u = (double)(x >> 11) * (1.0 / 9007199254740992.0);
    int64_t span = 2 * jitter_ns + 1;
    int64_t v = (int64_t)floor(u * (double)span);
    // Cannot happen while 2J + 1 is below 2^53, where a double holds it exactly; kept so the range
    // holds for larger J
    if (v >= span)
        v = span - 1;
    return v - jitter_ns;
}

int64_t frameclock_missed(int have_prev, int64_t prev_k, int64_t k)
{
    if (!have_prev || k <= prev_k)
        return 0;
    return k - prev_k - 1;
}
