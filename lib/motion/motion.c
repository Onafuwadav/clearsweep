/*
 * motion.c: the stage motion model. See motion.h for what each position means.
 * No QNX calls; this file builds and is tested on the Ubuntu host.
 */
#include "motion.h"

#include <math.h>
#include <string.h>

#define NS_PER_S 1e9

/* Largest duration, in ns, that we accept from a floating-point calculation. A little under
 * INT64_MAX (about 9.22e18 ns, or 292 years) so the conversion to int64_t is always safe. */
#define MAX_DURATION_NS_D 9.0e18

void motion_params_default(struct motion_params *p)
{
    p->speed_um_s   = 10.0;   /* ASSUMPTION: the plan's rough sweep speed (about 10 um/s) */
    p->accel_um_s2  = 100.0;  /* ASSUMPTION: reaches 10 um/s in 0.1 s (decisions.md) */
    p->step_um      = 0.05;   /* confirmed: 50.06 +- 1.51 nm per step (decisions.md) */
    p->backlash_um  = 6.9;    /* from the OpenFlexure paper, as the plan states */
    p->drift_um_s   = 0.001;  /* ASSUMPTION: 3.6 um per hour */
    p->drift_seed   = 0;      /* no draw: the rate is exactly drift_um_s */
    p->cmd_delay_ns = 0;      /* the plan: clock knobs default to zero for debugging */
}

uint64_t motion_splitmix64(uint64_t *state)
{
    /* Add a fixed odd constant to the state, then scramble a copy with shifts and
     * multiplications so that nearby states give unrelated outputs. All arithmetic is on
     * unsigned 64-bit integers, which wrap around the same way on every C compiler. */
    *state += UINT64_C(0x9E3779B97F4A7C15);
    uint64_t z = *state;
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

double motion_drift_rate(const struct motion_params *p)
{
    if (p->drift_seed == 0)
        return p->drift_um_s;
    uint64_t state = p->drift_seed;
    uint64_t x = motion_splitmix64(&state);
    /* Keep the top 53 bits (as many as a double holds exactly) and scale to [0, 1). */
    double u = (double)(x >> 11) * (1.0 / 9007199254740992.0);   /* 2^53 */
    /* Map [0, 1) to [-drift_um_s, +drift_um_s). */
    return p->drift_um_s * (2.0 * u - 1.0);
}

/* a + b with an overflow check. Returns MOTION_OK or MOTION_EOVERFLOW. */
static int add_ns(int64_t a, int64_t b, int64_t *out)
{
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
        return MOTION_EOVERFLOW;
    *out = a + b;
    return MOTION_OK;
}

/* a - b with an overflow check. Returns MOTION_OK or MOTION_EOVERFLOW. */
static int sub_ns(int64_t a, int64_t b, int64_t *out)
{
    if ((b > 0 && a < INT64_MIN + b) || (b < 0 && a > INT64_MAX + b))
        return MOTION_EOVERFLOW;
    *out = a - b;
    return MOTION_OK;
}

int motion_move_plan(struct motion_move *m, int64_t t0_ns, double z0_um, double z1_um,
                     double speed_um_s, double accel_um_s2)
{
    if (!isfinite(z0_um) || !isfinite(z1_um) || !isfinite(speed_um_s) ||
        !isfinite(accel_um_s2) || speed_um_s <= 0.0 || accel_um_s2 < 0.0)
        return MOTION_EINVAL;

    struct motion_move n;
    memset(&n, 0, sizeof n);
    n.t0_ns = t0_ns;
    n.z0_um = z0_um;
    n.z1_um = z1_um;
    n.speed_um_s = speed_um_s;
    n.accel_um_s2 = accel_um_s2;

    double dist = fabs(z1_um - z0_um);
    if (dist > 0.0 && accel_um_s2 == 0.0) {
        /* No ramp: full speed for the whole move. */
        n.t_ramp_s = 0.0;
        n.v_peak_um_s = speed_um_s;
        n.t_cruise_s = dist / speed_um_s;
    } else if (dist > 0.0) {
        /* Distance covered while speeding up from 0 to full speed: v^2 / (2a).
         * The same distance is covered again while slowing down. */
        double ramp_dist = speed_um_s * speed_um_s / (2.0 * accel_um_s2);
        if (2.0 * ramp_dist <= dist) {
            /* Trapezoid: speed up, cruise, slow down. */
            n.t_ramp_s = speed_um_s / accel_um_s2;
            n.v_peak_um_s = speed_um_s;
            n.t_cruise_s = (dist - 2.0 * ramp_dist) / speed_um_s;
        } else {
            /* Triangle: half the distance speeding up, half slowing down.
             * dist/2 = a * t^2 / 2, so t = sqrt(dist / a). */
            n.t_ramp_s = sqrt(dist / accel_um_s2);
            n.v_peak_um_s = accel_um_s2 * n.t_ramp_s;
            n.t_cruise_s = 0.0;
        }
    }

    double dur_ns_d = (2.0 * n.t_ramp_s + n.t_cruise_s) * NS_PER_S;
    if (!(dur_ns_d < MAX_DURATION_NS_D))
        return MOTION_EOVERFLOW;
    n.duration_ns = (int64_t)llround(dur_ns_d);
    if (add_ns(t0_ns, n.duration_ns, &n.t_end_ns) != MOTION_OK)
        return MOTION_EOVERFLOW;

    *m = n;
    return MOTION_OK;
}

double motion_move_z_at(const struct motion_move *m, int64_t t_ns)
{
    if (t_ns <= m->t0_ns)
        return m->z0_um;
    if (t_ns >= m->t_end_ns)
        return m->z1_um;

    /* Here t0 < t < t_end, so t - t0 is between 0 and duration_ns: it cannot overflow. */
    double tau = (double)(t_ns - m->t0_ns) / NS_PER_S;   /* seconds since the start */
    double a = m->accel_um_s2;
    double tr = m->t_ramp_s;
    double tc = m->t_cruise_s;
    double total = 2.0 * tr + tc;
    double dist = fabs(m->z1_um - m->z0_um);
    double s;   /* distance travelled so far */

    if (a == 0.0) {
        s = m->v_peak_um_s * tau;                              /* no ramp: constant speed */
        if (s > dist)
            s = dist;   /* the end time was rounded to a whole ns */
    } else if (tau < tr) {
        s = 0.5 * a * tau * tau;                               /* speeding up */
    } else if (tau < tr + tc) {
        s = 0.5 * a * tr * tr + m->v_peak_um_s * (tau - tr);  /* cruising */
    } else {
        double left = total - tau;                             /* slowing down */
        if (left < 0.0)
            left = 0.0;
        s = dist - 0.5 * a * left * left;
    }
    return (m->z1_um >= m->z0_um) ? m->z0_um + s : m->z0_um - s;
}

/*
 * True z, before drift, during one move, at true-motion time tau (already shifted back by the
 * command delay). lash0 is the true z when this move's true motion began.
 * Upward move: the stage is pushed from below, so true z is the higher of lash0 and the command.
 * Downward move: the stage follows `backlash` above the command, so true z is the lower of lash0
 * and command + backlash. Inside the gap the stage does not move.
 */
static double lash_at(const struct motion_move *m, double lash0, double backlash, int64_t tau)
{
    double c = motion_move_z_at(m, tau);
    if (m->z1_um >= m->z0_um)
        return (c > lash0) ? c : lash0;
    return (c + backlash < lash0) ? c + backlash : lash0;
}

int motion_stage_init(struct motion_stage *s, const struct motion_params *p,
                      int64_t t_ns, double z_um)
{
    if (!isfinite(p->speed_um_s) || p->speed_um_s <= 0.0 ||
        !isfinite(p->accel_um_s2) || p->accel_um_s2 < 0.0 ||
        !isfinite(p->step_um) || p->step_um <= 0.0 ||
        !isfinite(p->backlash_um) || p->backlash_um < 0.0 ||
        !isfinite(p->drift_um_s) || p->cmd_delay_ns < 0 || !isfinite(z_um))
        return MOTION_EINVAL;

    memset(s, 0, sizeof *s);
    s->p = *p;
    s->t_init_ns = t_ns;
    s->drift_rate_um_s = motion_drift_rate(p);   /* drawn once for the whole run */
    /* The setup is stored as a zero-length move, so every lookup works the same way. */
    int rc = motion_move_plan(&s->moves[0], t_ns, z_um, z_um, p->speed_um_s, p->accel_um_s2);
    if (rc != MOTION_OK)
        return rc;
    s->lash_start_um[0] = z_um;   /* last approach upward: true z equals commanded z */
    s->count = 1;
    s->init_evicted = 0;
    return MOTION_OK;
}

int motion_stage_command(struct motion_stage *s, int64_t t_ns, double target_um,
                         double speed_um_s, double accel_um_s2)
{
    const struct motion_move *last = &s->moves[0];
    if (t_ns < last->t_end_ns)
        return MOTION_EBUSY;

    struct motion_move n;
    int rc = motion_move_plan(&n, t_ns, last->z1_um, target_um, speed_um_s, accel_um_s2);
    if (rc != MOTION_OK)
        return rc;

    /* True z (before drift) at the end of the last move. Its true motion ends at
     * t_end + delay, and the new move's true motion starts at t_ns + delay, which is not
     * earlier, so the two never overlap. */
    double lash_end = lash_at(last, s->lash_start_um[0], s->p.backlash_um, last->t_end_ns);

    /* Shift the history down by one; the oldest entry falls off if it is full. */
    int keep = s->count < MOTION_HISTORY ? s->count : MOTION_HISTORY - 1;
    if (s->count == MOTION_HISTORY)
        s->init_evicted = 1;
    memmove(&s->moves[1], &s->moves[0], (size_t)keep * sizeof s->moves[0]);
    memmove(&s->lash_start_um[1], &s->lash_start_um[0], (size_t)keep * sizeof s->lash_start_um[0]);
    s->moves[0] = n;
    s->lash_start_um[0] = lash_end;
    s->count = keep + 1;
    return MOTION_OK;
}

const struct motion_move *motion_stage_last_move(const struct motion_stage *s)
{
    return &s->moves[0];
}

/* Index of the newest move that had started by time t, or -1 if none did. */
static int find_move(const struct motion_stage *s, int64_t t_ns)
{
    for (int i = 0; i < s->count; i++)
        if (t_ns >= s->moves[i].t0_ns)
            return i;
    return -1;
}

int motion_stage_commanded_z(const struct motion_stage *s, int64_t t_ns, double *z_um)
{
    int i = find_move(s, t_ns);
    if (i >= 0) {
        *z_um = motion_move_z_at(&s->moves[i], t_ns);
        return MOTION_OK;
    }
    if (s->init_evicted)
        return MOTION_ETOOOLD;
    /* Before setup the stage was at rest at the setup z. */
    *z_um = s->moves[s->count - 1].z0_um;
    return MOTION_OK;
}

int motion_stage_reported_z(const struct motion_stage *s, int64_t t_ns, double *z_um)
{
    double c;
    int rc = motion_stage_commanded_z(s, t_ns, &c);
    if (rc != MOTION_OK)
        return rc;
    /* Round to the nearest whole step (halfway cases round away from zero). */
    *z_um = round(c / s->p.step_um) * s->p.step_um;
    return MOTION_OK;
}

int motion_stage_true_z(const struct motion_stage *s, int64_t t_ns, double *z_um)
{
    /* The true motion runs cmd_delay_ns behind the command, so look the move up at t - delay. */
    int64_t tau;
    if (sub_ns(t_ns, s->p.cmd_delay_ns, &tau) != MOTION_OK)
        return MOTION_EOVERFLOW;

    double lash;
    int i = find_move(s, tau);
    if (i >= 0) {
        lash = lash_at(&s->moves[i], s->lash_start_um[i], s->p.backlash_um, tau);
    } else if (!s->init_evicted) {
        lash = s->lash_start_um[s->count - 1];   /* at rest since before setup */
    } else {
        return MOTION_ETOOOLD;
    }

    /* Drift grows steadily from setup time. Before setup there is none. */
    double drift = 0.0;
    if (t_ns > s->t_init_ns) {
        int64_t since;
        if (sub_ns(t_ns, s->t_init_ns, &since) != MOTION_OK)
            return MOTION_EOVERFLOW;
        drift = s->drift_rate_um_s * ((double)since / NS_PER_S);
    }

    *z_um = lash + drift;
    return MOTION_OK;
}
