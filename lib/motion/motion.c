// Stage motion model: positions as formulas of time; see motion.h for what each one means
#include "motion.h"

#include <math.h>
#include <string.h>

#define NS_PER_S 1e9

// Largest duration accepted from a floating-point sum, in ns: just under INT64_MAX (about
// 9.22e18 ns), so converting to int64_t is always safe.
#define MAX_DURATION_NS_D 9.0e18

void motion_params_default(struct motion_params *p)
{
    // ASSUMPTION: 10 µm/s top speed, the rough sweep speed.
    p->speed_um_s   = 10.0;
    // ASSUMPTION: 100 µm/s^2, reaching 10 µm/s in 0.1 s.
    p->accel_um_s2  = 100.0;
    // Measured 50.06 +- 1.51 nm per step.
    p->step_um      = 0.05;
    // OpenFlexure paper's backlash, 6.9 µm.
    p->backlash_um  = 6.9;
    // ASSUMPTION: 0.001 µm/s drift, 3.6 µm per hour.
    p->drift_um_s   = 0.001;
    // No draw: the rate is exactly drift_um_s
    p->drift_seed   = 0;
    // Timing knobs default to 0 ns, for debugging
    p->cmd_delay_ns = 0;
}

uint64_t motion_splitmix64(uint64_t *state)
{
    // Unsigned 64-bit arithmetic wraps the same way on every compiler, so every platform gives the
    // same sequence; the mixing makes nearby states give unrelated outputs.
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
    // Top 53 bits, as many as a double holds exactly, scaled to [0, 1) by 2^53.
    double u = (double)(x >> 11) * (1.0 / 9007199254740992.0);
    return p->drift_um_s * (2.0 * u - 1.0);
}

// Returns a + b in *out, or MOTION_EOVERFLOW.
static int add_ns(int64_t a, int64_t b, int64_t *out)
{
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b))
        return MOTION_EOVERFLOW;
    *out = a + b;
    return MOTION_OK;
}

// Returns a - b in *out, or MOTION_EOVERFLOW.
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
        n.t_ramp_s = 0.0;
        n.v_peak_um_s = speed_um_s;
        n.t_cruise_s = dist / speed_um_s;
    } else if (dist > 0.0) {
        // Distance (µm) covered speeding up to full speed, v^2 / (2a), and again slowing down.
        double ramp_dist = speed_um_s * speed_um_s / (2.0 * accel_um_s2);
        if (2.0 * ramp_dist <= dist) {
            n.t_ramp_s = speed_um_s / accel_um_s2;
            n.v_peak_um_s = speed_um_s;
            n.t_cruise_s = (dist - 2.0 * ramp_dist) / speed_um_s;
        } else {
            // Triangle: half the distance speeding up, half slowing down, so t = sqrt(dist / a).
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

    // t0 < t < t_end here, so t - t0 cannot overflow; tau is in seconds since the start.
    double tau = (double)(t_ns - m->t0_ns) / NS_PER_S;
    double a = m->accel_um_s2;
    double tr = m->t_ramp_s;
    double tc = m->t_cruise_s;
    double total = 2.0 * tr + tc;
    double dist = fabs(m->z1_um - m->z0_um);
    // Distance travelled so far (µm)
    double s;

    if (a == 0.0) {
        s = m->v_peak_um_s * tau;
        if (s > dist)
            // The end time was rounded to a whole ns
            s = dist;
    } else if (tau < tr) {
        // Speeding up
        s = 0.5 * a * tau * tau;
    } else if (tau < tr + tc) {
        // Cruising
        s = 0.5 * a * tr * tr + m->v_peak_um_s * (tau - tr);
    } else {
        // Slowing down
        double left = total - tau;
        if (left < 0.0)
            left = 0.0;
        s = dist - 0.5 * a * left * left;
    }
    return (m->z1_um >= m->z0_um) ? m->z0_um + s : m->z0_um - s;
}

// move, true z when its true motion began (lash0), tau already delayed -> true z before drift.
// Upward moves push from below; downward ones trail the command by the backlash above it.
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
    // Drawn once for the whole run
    s->drift_rate_um_s = motion_drift_rate(p);
    // The setup is a zero-length move, so every lookup works the same way.
    int rc = motion_move_plan(&s->moves[0], t_ns, z_um, z_um, p->speed_um_s, p->accel_um_s2);
    if (rc != MOTION_OK)
        return rc;
    // Last approach upward: true z equals commanded z
    s->lash_start_um[0] = z_um;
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

    // The last move's true motion ends at t_end + delay and the new one starts at t_ns + delay, not
    // earlier, so the two never overlap.
    double lash_end = lash_at(last, s->lash_start_um[0], s->p.backlash_um, last->t_end_ns);

    // The oldest entry falls off when the history is full.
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

// Returns the index of the newest move started by t_ns, or -1 if none had.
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
    // Before setup the stage was at rest at the setup z.
    *z_um = s->moves[s->count - 1].z0_um;
    return MOTION_OK;
}

int motion_stage_reported_z(const struct motion_stage *s, int64_t t_ns, double *z_um)
{
    double c;
    int rc = motion_stage_commanded_z(s, t_ns, &c);
    if (rc != MOTION_OK)
        return rc;
    // Halfway cases round away from zero.
    *z_um = round(c / s->p.step_um) * s->p.step_um;
    return MOTION_OK;
}

int motion_stage_true_z(const struct motion_stage *s, int64_t t_ns, double *z_um)
{
    // The true motion runs cmd_delay_ns behind the command.
    int64_t tau;
    if (sub_ns(t_ns, s->p.cmd_delay_ns, &tau) != MOTION_OK)
        return MOTION_EOVERFLOW;

    double lash;
    int i = find_move(s, tau);
    if (i >= 0) {
        lash = lash_at(&s->moves[i], s->lash_start_um[i], s->p.backlash_um, tau);
    } else if (!s->init_evicted) {
        // At rest since before setup
        lash = s->lash_start_um[s->count - 1];
    } else {
        return MOTION_ETOOOLD;
    }

    // Drift grows steadily from setup; there is none before it.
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
