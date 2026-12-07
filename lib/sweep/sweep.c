/*
 * sweep.c: focusd's per-frame arithmetic and capture rules. See sweep.h.
 * No QNX calls; builds and is tested on the Ubuntu host.
 */
#include "sweep.h"

#include <errno.h>
#include <math.h>
#include <stddef.h>
#include <string.h>

#include "../motion/motion.h"

static const char *const frame_status_names[SWEEP_N_STATUS] = {
    "scored", "late", "timeout", "gone", "repeat", "dark", "ramp"
};

const char *sweep_frame_status_name(int status)
{
    if (status < 0 || status >= SWEEP_N_STATUS)
        return NULL;
    return frame_status_names[status];
}

const char *sweep_method_name(int method)
{
    switch (method) {
    case CS_METHOD_CLEARSWEEP:  return "clearsweep";
    case CS_METHOD_FLOWB:       return "flowb";
    case CS_METHOD_FLOWB_RAMPS: return "flowb_ramps";
    case CS_METHOD_STOPGO:      return "stopgo";
    default:                    return NULL;
    }
}

int sweep_method_from_name(const char *name)
{
    if (!name)
        return 0;
    for (int m = CS_METHOD_CLEARSWEEP; m <= CS_METHOD_STOPGO; m++)
        if (strcmp(name, sweep_method_name(m)) == 0)
            return m;
    return 0;
}

const char *sweep_af_status_name(int status)
{
    switch (status) {
    case CS_AF_OK:           return "ok";
    case CS_AF_EDGE:         return "edge";
    case CS_AF_LOW_SIGNAL:   return "low_signal";
    case CS_AF_CAMERA_FAULT: return "camera_fault";
    case CS_AF_BUSY:         return "busy";
    case CS_AF_ERROR:        return "error";
    default:                 return NULL;
    }
}

/* lib/motion's plan of a cs_plan: the same call staged makes, so the same numbers. */
static int plan_of(const struct cs_plan *p, struct motion_move *m)
{
    if (!p)
        return SWEEP_EINVAL;
    if (motion_move_plan(m, p->t0_ns, p->z0_um, p->z1_um, p->speed_um_s, p->accel_um_s2)
        != MOTION_OK)
        return SWEEP_EINVAL;
    return SWEEP_OK;
}

int sweep_z_plan(const struct cs_plan *p, int64_t t_ns, double *z)
{
    struct motion_move m;
    if (!z || plan_of(p, &m) != SWEEP_OK)
        return SWEEP_EINVAL;
    *z = motion_move_z_at(&m, t_ns);
    return SWEEP_OK;
}

double sweep_z_twopoint(int64_t t_before, double z_before, int64_t t_after, double z_after,
                        int64_t t_ns)
{
    if (t_after <= t_before || t_ns <= t_before)
        return z_before;
    if (t_ns >= t_after)
        return z_after;
    /* Fraction of the way from the first reading to the second. The times are subtracted as
     * whole numbers first, so no precision is lost on large CLOCK_MONOTONIC values. */
    double f = (double)(t_ns - t_before) / (double)(t_after - t_before);
    return z_before + f * (z_after - z_before);
}

int sweep_in_ramp(const struct cs_plan *p, int64_t t_ns)
{
    struct motion_move m;
    if (plan_of(p, &m) != SWEEP_OK)
        return SWEEP_EINVAL;
    if (m.t_ramp_s <= 0.0)
        return 0;   /* no ramp: every frame is taken at full speed */
    int64_t ramp_ns = (int64_t)llround(m.t_ramp_s * 1e9);
    if (t_ns >= m.t0_ns && t_ns <= m.t0_ns + ramp_ns)
        return 1;
    if (t_ns >= m.t_end_ns - ramp_ns && t_ns <= m.t_end_ns)
        return 1;
    return 0;
}

int sweep_stopgo_z(double centre, double step, int n, double *out)
{
    if (!out || n < 1 || !isfinite(centre) || !isfinite(step) || !(step > 0.0))
        return SWEEP_EINVAL;
    for (int i = 0; i < n; i++)
        out[i] = centre + ((double)i - (double)(n - 1) / 2.0) * step;
    return SWEEP_OK;
}

int64_t sweep_first_frame_from(int64_t t0, int64_t period, int64_t t_ns)
{
    if (period <= 0)
        return -1;
    if (t_ns <= t0)
        return 0;
    /* ceil((t - t0) / period) for t > t0, in whole numbers. */
    return (t_ns - t0 + period - 1) / period;
}

int64_t sweep_last_frame_to(int64_t t0, int64_t period, int64_t t_ns)
{
    if (period <= 0 || t_ns < t0)
        return -1;
    return (t_ns - t0) / period;
}

enum sweep_capture_rc sweep_capture_rc_from_errno(int err)
{
    if (err == 0)
        return SWEEP_CAP_REPLY;
    if (err == ETIMEDOUT)
        return SWEEP_CAP_TIMEOUT;
    if (err == ESRCH || err == EBADF)
        return SWEEP_CAP_GONE;
    return SWEEP_CAP_ERROR;
}

int sweep_track_init(struct sweep_track *t, int64_t deadline_ns, int late_run_max)
{
    if (!t || deadline_ns <= 0 || late_run_max < 1)
        return SWEEP_EINVAL;
    memset(t, 0, sizeof *t);
    t->deadline_ns = deadline_ns;
    t->late_run_max = late_run_max;
    t->last_frame = -1;
    return SWEEP_OK;
}

int sweep_track_capture(struct sweep_track *t, enum sweep_capture_rc rc, int64_t frame_no,
                        int64_t age_ns, int *abandon)
{
    *abandon = 0;
    int status;
    switch (rc) {
    case SWEEP_CAP_GONE:
        *abandon = 1;
        return SWEEP_GONE;
    case SWEEP_CAP_TIMEOUT:
        t->late_run++;
        status = SWEEP_TIMEOUT;
        break;
    case SWEEP_CAP_REPLY:
        if (t->have_seen && frame_no <= t->last_frame)
            return SWEEP_REPEAT;   /* already seen: neither late nor on time */
        t->have_seen = 1;
        t->last_frame = frame_no;
        if (age_ns > t->deadline_ns) {
            t->late_run++;
            status = SWEEP_LATE;
        } else {
            t->late_run = 0;
            status = SWEEP_SCORED;
        }
        break;
    default:
        *abandon = 1;
        return -1;
    }
    if (t->late_run >= t->late_run_max)
        *abandon = 1;
    return status;
}
