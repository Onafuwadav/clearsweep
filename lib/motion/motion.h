/*
 * motion.h: the stage motion model that `staged` uses. Plain C, no QNX calls.
 *
 * The stage does not tick: a move is stored as a plan (start time, start z, target z, speed,
 * acceleration), and the position at any instant is worked out from that plan by a formula.
 *
 * Three positions exist at every instant t:
 *   - commanded z: where the plan says the stage is. The controller is told this plan, and the
 *     plan assumes the motion starts the moment the move is commanded.
 *   - reported z:  commanded z rounded to the nearest whole motor step. This is all an open-loop
 *     stepper controller knows.
 *   - true z:      where the stage really is. It follows the commanded path, but
 *       (a) starts `cmd_delay_ns` after the command (like a slow serial link to the motor board),
 *       (b) has backlash: after the direction reverses, the commanded path must travel
 *           `backlash_um` before the stage moves at all,
 *       (c) drifts slowly and steadily, at `drift_um_s`, from the moment the stage is set up.
 *
 * Units: z in micrometres (um) as double; times in nanoseconds as int64_t, read from
 * CLOCK_MONOTONIC by the caller (CLOCK_MONOTONIC is a clock that only ever counts forward and is
 * not changed when someone sets the wall-clock time).
 *
 * Backlash convention: after an upward approach, true z equals commanded z (apart from drift).
 * After a downward approach, true z sits `backlash_um` above commanded z. Between those two, true
 * z does not move while the command travels through the gap.
 */
#ifndef CLEARSWEEP_MOTION_H
#define CLEARSWEEP_MOTION_H

#include <stdint.h>

/* Return codes. Every function that can fail returns one of these. */
#define MOTION_OK          0
#define MOTION_EINVAL     (-1) /* a parameter is out of range or not a finite number */
#define MOTION_EBUSY      (-2) /* a new move was commanded before the last one's planned end */
#define MOTION_EOVERFLOW  (-3) /* a time calculation would not fit in a 64-bit integer */
#define MOTION_ETOOOLD    (-4) /* t is earlier than the oldest move still kept in the history */

/* Every stage parameter, in one place. motion_params_default() fills in the values below. */
struct motion_params {
    double  speed_um_s;   /* top speed of a move.            Default 10 um/s.   ASSUMPTION */
    double  accel_um_s2;  /* acceleration and deceleration.  Default 100 um/s^2. ASSUMPTION
                             (docs/notes/decisions.md). 0 means "no ramp": full speed from
                             the first step to the last, the firmware's default
                             (docs/notes/camera-and-stage.md, "Acceleration"). */
    double  step_um;      /* one motor step.                 Default 0.05 um, confirmed
                             (50.06 +- 1.51 nm per step, docs/notes/camera-and-stage.md) */
    double  backlash_um;  /* gap taken up on reversal.       Default 6.9 um, from the
                             OpenFlexure paper (docs/plan.md) */
    double  drift_um_s;   /* size of the steady drift of true z. Default 0.001 um/s. ASSUMPTION.
                             With drift_seed 0 this is the drift rate itself; otherwise the
                             run's rate is drawn between -drift_um_s and +drift_um_s. */
    uint64_t drift_seed;  /* seed for this run's drift rate. Default 0: no draw, the rate is
                             exactly drift_um_s (used by the hand-worked tests). */
    int64_t cmd_delay_ns; /* true motion starts this long after the command.
                             Default 0 (the plan: zero for debugging). */
};

/* Fill p with the defaults listed above. */
void motion_params_default(struct motion_params *p);

/*
 * splitmix64: a small, self-contained random number generator. Each call moves *state on and
 * returns the next 64-bit number. It is written here (not the C library's rand()) so the host
 * and QNX produce exactly the same numbers from the same seed.
 */
uint64_t motion_splitmix64(uint64_t *state);

/*
 * The drift rate a run uses, in um/s. Seed 0: exactly p->drift_um_s. Any other seed: one number
 * drawn from splitmix64 with that seed, spread evenly between -drift_um_s and +drift_um_s.
 * The same seed always gives the same rate.
 */
double motion_drift_rate(const struct motion_params *p);

/*
 * One move plan. Fill it with motion_move_plan(); the fields after the first five are worked out
 * from them. The speed profile is a trapezoid (speed up at `accel`, cruise at `speed`, slow down
 * at `accel`), or a triangle when the move is too short to reach full speed.
 * With accel 0 ("no ramp") the stage runs at `speed` from the start to the end: t_ramp_s is 0,
 * the whole move is cruise, and z changes in a straight line from z0 to z1.
 */
struct motion_move {
    int64_t t0_ns;        /* when the move was commanded (and, in the plan, when it starts) */
    double  z0_um;        /* start z */
    double  z1_um;        /* target z */
    double  speed_um_s;   /* top speed asked for */
    double  accel_um_s2;  /* acceleration asked for; 0 = no ramp */

    double  t_ramp_s;     /* time spent speeding up; the same time is spent slowing down */
    double  t_cruise_s;   /* time spent at top speed (0 for a triangle) */
    double  v_peak_um_s;  /* highest speed reached (less than speed_um_s for a triangle) */
    int64_t duration_ns;  /* whole move, rounded to the nearest ns */
    int64_t t_end_ns;     /* t0_ns + duration_ns */
};

/* Plan a move. speed must be above 0 and accel 0 (no ramp) or above.
 * Returns MOTION_OK, MOTION_EINVAL or MOTION_EOVERFLOW (end time too large). */
int motion_move_plan(struct motion_move *m, int64_t t0_ns, double z0_um, double z1_um,
                     double speed_um_s, double accel_um_s2);

/* Commanded z of one move at time t. Before t0 it is z0; at or after the end it is z1. */
double motion_move_z_at(const struct motion_move *m, int64_t t_ns);

/* How many past moves a stage keeps, so that "where was the stage at time t" can still be
 * answered for t a little in the past (for example a frame timestamp from before the last
 * command). */
#define MOTION_HISTORY 4

/* The whole simulated stage. Set up with motion_stage_init(); do not edit the fields directly. */
struct motion_stage {
    struct motion_params p;
    int64_t t_init_ns;                    /* when the stage was set up; drift counts from here */
    double  drift_rate_um_s;              /* this run's drift rate, drawn once at setup */
    int     count;                        /* how many entries of moves[] are in use */
    int     init_evicted;                 /* 1 once the setup entry has fallen off the history */
    struct motion_move moves[MOTION_HISTORY];  /* moves[0] is the newest */
    double  lash_start_um[MOTION_HISTORY];     /* true z (before drift) when each move's true
                                                  motion begins */
};

/*
 * Set up a stage at rest at z_um at time t_ns. The stage is taken to have been at rest there
 * forever before, with its last approach upward (so true z equals commanded z).
 * Returns MOTION_OK or MOTION_EINVAL.
 */
int motion_stage_init(struct motion_stage *s, const struct motion_params *p,
                      int64_t t_ns, double z_um);

/*
 * Command a move to target_um at time t_ns, starting from the last move's target.
 * The last move must have reached its planned end (t_ns >= its t_end_ns), otherwise
 * MOTION_EBUSY. Also MOTION_EINVAL or MOTION_EOVERFLOW.
 */
int motion_stage_command(struct motion_stage *s, int64_t t_ns, double target_um,
                         double speed_um_s, double accel_um_s2);

/* The newest move plan: what `staged` tells the controller. */
const struct motion_move *motion_stage_last_move(const struct motion_stage *s);

/* The three positions at time t_ns. Each returns MOTION_OK and writes *z_um, or an error code
 * (MOTION_ETOOOLD, MOTION_EOVERFLOW) and leaves *z_um unchanged. */
int motion_stage_commanded_z(const struct motion_stage *s, int64_t t_ns, double *z_um);
int motion_stage_reported_z(const struct motion_stage *s, int64_t t_ns, double *z_um);
int motion_stage_true_z(const struct motion_stage *s, int64_t t_ns, double *z_um);

#endif /* CLEARSWEEP_MOTION_H */
