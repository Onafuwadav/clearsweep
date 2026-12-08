// Stage motion: commands and time (ns) -> commanded, reported and true z (µm), with delay, drift.

#ifndef CLEARSWEEP_MOTION_H
#define CLEARSWEEP_MOTION_H

#include <stdint.h>

#define MOTION_OK          0
// A parameter is out of range or not a finite number
#define MOTION_EINVAL     (-1)
// A new move was commanded before the last one's planned end
#define MOTION_EBUSY      (-2)
// A time calculation would not fit in a 64-bit integer
#define MOTION_EOVERFLOW  (-3)
// t is earlier than the oldest move still kept in the history
#define MOTION_ETOOOLD    (-4)

// Every stage parameter; motion_params_default() fills in the defaults.
struct motion_params {
    // ASSUMPTION: speed_um_s = 10 µm/s, the top speed of a move.
    double  speed_um_s;
    // ASSUMPTION: accel_um_s2 = 100 µm/s^2. 0 means no ramp, full speed from first step to last,
    // the firmware's default.
    double  accel_um_s2;
    // One motor step, 0.05 µm (measured 50.06 +- 1.51 nm).
    double  step_um;
    // Gap taken up after the direction reverses, 6.9 µm (the OpenFlexure paper's figure).
    double  backlash_um;
    // ASSUMPTION: drift_um_s = 0.001 µm/s. With drift_seed 0 this is the rate; otherwise the run's
    // rate is drawn between -drift_um_s and +drift_um_s.
    double  drift_um_s;
    // Seed for the run's drift rate; 0 means no draw, exactly drift_um_s (hand-worked tests).
    uint64_t drift_seed;
    // True motion starts this long after the command, in ns; default 0.
    int64_t cmd_delay_ns;
};

// Fills *p with the defaults given above.
void motion_params_default(struct motion_params *p);

// Takes *state, advances it and returns the next 64-bit number; written here, not rand(), so the
// host and QNX give exactly the same numbers from the same seed.
uint64_t motion_splitmix64(uint64_t *state);

// Returns the run's drift rate in µm/s: drift_um_s for seed 0, else one draw from that seed,
// even between -drift_um_s and +drift_um_s.
double motion_drift_rate(const struct motion_params *p);

// One move plan, filled by motion_move_plan(): a trapezoid speed profile (a triangle if too short
// for full speed); with accel 0 the whole move is cruise, a straight line from z0 to z1.
struct motion_move {
    // When the move was commanded, and in the plan when it starts (ns)
    int64_t t0_ns;
    // Start z (µm)
    double  z0_um;
    // Target z (µm)
    double  z1_um;
    // Top speed asked for (µm/s)
    double  speed_um_s;
    // Acceleration asked for (µm/s^2); 0 means no ramp
    double  accel_um_s2;

    // Time spent speeding up, and again slowing down (s)
    double  t_ramp_s;
    // Time spent at top speed (s); 0 for a triangle
    double  t_cruise_s;
    // Highest speed reached (µm/s); below speed_um_s for a triangle
    double  v_peak_um_s;
    // Whole move, rounded to the nearest ns
    int64_t duration_ns;
    int64_t t_end_ns;
};

// Takes the start time (ns), start and target z (µm), speed (> 0) and accel (>= 0) and fills *m.
// Returns MOTION_EINVAL for bad values, MOTION_EOVERFLOW if the end time is too large.
int motion_move_plan(struct motion_move *m, int64_t t0_ns, double z0_um, double z1_um,
                     double speed_um_s, double accel_um_s2);

// Returns one move's commanded z (µm) at t: z0 before t0, z1 from its end on.
double motion_move_z_at(const struct motion_move *m, int64_t t_ns);

// Past moves kept, so "where was the stage at t" can be answered for a frame timestamp from before
// the last command.
#define MOTION_HISTORY 4

// The whole simulated stage; set up with motion_stage_init() and never edited directly.
struct motion_stage {
    struct motion_params p;
    // When the stage was set up (ns); drift counts from here
    int64_t t_init_ns;
    // This run's drift rate (µm/s), drawn once at setup
    double  drift_rate_um_s;
    // Entries of moves[] in use
    int     count;
    // 1 once the setup entry has fallen off the history
    int     init_evicted;
    // moves[0] is the newest
    struct motion_move moves[MOTION_HISTORY];
    // True z before drift (µm) when each move's true motion begins
    double  lash_start_um[MOTION_HISTORY];
};

// Sets up a stage at rest at z_um at t_ns, its last approach upward (true z equals commanded z).
// Returns MOTION_EINVAL for bad parameters.
int motion_stage_init(struct motion_stage *s, const struct motion_params *p,
                      int64_t t_ns, double z_um);

// Commands a move from the last target to target_um at t_ns.
// Returns MOTION_EBUSY before the last move's planned end, MOTION_EINVAL or MOTION_EOVERFLOW.
int motion_stage_command(struct motion_stage *s, int64_t t_ns, double target_um,
                         double speed_um_s, double accel_um_s2);

// Returns the newest move plan: what staged tells the controller.
const struct motion_move *motion_stage_last_move(const struct motion_stage *s);

// Each writes the stage's z (µm) at t_ns to *z_um: commanded, whole-step reported, or true.
// Returns MOTION_ETOOOLD or MOTION_EOVERFLOW, leaving *z_um alone, if it cannot.
int motion_stage_commanded_z(const struct motion_stage *s, int64_t t_ns, double *z_um);
int motion_stage_reported_z(const struct motion_stage *s, int64_t t_ns, double *z_um);
// True z sits backlash_um above commanded z after a downward approach, equal after an upward
// one, and stays still while the command crosses the gap; drift adds on top.
int motion_stage_true_z(const struct motion_stage *s, int64_t t_ns, double *z_um);

#endif
