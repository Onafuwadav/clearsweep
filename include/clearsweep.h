// Messages shared by the ClearSweep processes: times in ns (CLOCK_MONOTONIC), z in µm.

#ifndef CLEARSWEEP_H
#define CLEARSWEEP_H

#include <stdint.h>

#ifdef __QNX__
// QNX's __DIOF / __DIOTF build devctl() command numbers; devctl() returns an error number, not
// errno.
#include <devctl.h>
#endif

// ---- staged: the simulated focus stage

// Tiles are numbered blood tiles by tile_y then tile_x (0..99), zea/8 (100), USAF/11 (101), as
// lib/tiles.

// Moves, the commanded plan and reported z, for focusd and scand. Kept separate from the true z;
// created for root only (mode 0600).
#define CS_PATH_FOCUS     "/dev/focus"
// True z and tile at a time, for camd alone, so nothing else learns the true position; root only.
#define CS_PATH_FOCUS_SIM "/dev/focus_sim"

// staged uses codes 0x10 to 0x1F of the _DCMD_MISC class.
#define CS_STAGED_DCMD_BASE 0x10

// A z move's commanded plan, all an open-loop controller knows: lib/motion's profile from t0_ns.
// The true motion may start later (staged.cmd_delay_ms); the reply never says so.
struct cs_plan {
    // Commanded start: when staged handled the command
    int64_t t0_ns;
    // Commanded end; a new z command before it gets EBUSY
    int64_t t_end_ns;
    // Start z: the previous move's target
    double  z0_um;
    // Target z
    double  z1_um;
    // Top speed of this move, µm/s
    double  speed_um_s;
    // The stage's acceleration, µm/s^2; 0 means no ramp
    double  accel_um_s2;
};

// MOVE: errors EBUSY (a z or XY move not yet ended) and EINVAL (target not finite or beyond
// +-100000 µm, speed below 0, not finite, or above staged.speed_um_s).
struct cs_move_in {
    double z_target_um;
    // µm/s; 0 means the stage's top speed, staged.speed_um_s
    double speed_um_s;
};
union cs_move_msg {
    struct cs_move_in i;
    struct cs_plan    o;
};

// SWEEP: the scored move from z_start_um to z_end_um, from where the stage already is (to 1e-6 µm,
// after focusd's backlash take-up). Errors as MOVE, and EINVAL if it is not at z_start_um.
struct cs_sweep_in {
    double z_start_um;
    double z_end_um;
    // µm/s; 0 means the stage's top speed, staged.speed_um_s
    double speed_um_s;
    // Padding: set to 0
    double zero;
};
union cs_sweep_msg {
    struct cs_sweep_in i;
    struct cs_plan     o;
};

// GET_POS: the time and the commanded z rounded to a whole step, all an open-loop stepper knows.
// Never fails.
struct cs_pos {
    // When staged read the clock for this answer
    int64_t t_ns;
    // Commanded z at t_ns, rounded to a whole number of steps
    double  z_reported_um;
    // The step size, µm (staged.step_um)
    double  step_um;
    // The current tile (the last MOVE_XY's, once it has arrived)
    int32_t tile;
    // Padding: 0
    int32_t zero;
};

// MOVE_XY: delay staged.xy_delay_ms; the new tile counts from t_arrive_ns (none if same tile).
// Errors: EBUSY, EINVAL (no such tile), EINTR (unblocked early; the stage still arrives).
struct cs_move_xy_in {
    int32_t tile;
    // Padding: set to 0
    int32_t zero;
};
struct cs_move_xy_out {
    // When staged handled the command
    int64_t t_cmd_ns;
    // t_cmd_ns + the XY delay: the new tile counts from here on
    int64_t t_arrive_ns;
    int32_t tile;
    // Padding: 0
    int32_t zero;
};
union cs_move_xy_msg {
    struct cs_move_xy_in  i;
    struct cs_move_xy_out o;
};

// POS_AT, /dev/focus_sim only: true z (delayed command, backlash, drift) and tile at t_ns.
// Errors ERANGE if t_ns is later than now or older than the 4 moves lib/motion keeps.
struct cs_pos_at_in {
    int64_t t_ns;
};
struct cs_pos_at_out {
    // The time asked about
    int64_t t_ns;
    // True z at t_ns
    double  true_z_um;
    // The tile at t_ns
    int32_t tile;
    // Padding: 0
    int32_t zero;
};
union cs_pos_at_msg {
    struct cs_pos_at_in  i;
    struct cs_pos_at_out o;
};

#ifdef __QNX__
// __DIOTF: data goes to the server and comes back; __DIOF: data only comes back.
#define CS_DCMD_MOVE    __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 0, union cs_move_msg)
#define CS_DCMD_SWEEP   __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 1, union cs_sweep_msg)
#define CS_DCMD_GET_POS __DIOF(_DCMD_MISC,  CS_STAGED_DCMD_BASE + 2, struct cs_pos)
#define CS_DCMD_MOVE_XY __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 3, union cs_move_xy_msg)
// POS_AT is refused (ENOTTY) on /dev/focus, and the four above on /dev/focus_sim.
#define CS_DCMD_POS_AT  __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 4, union cs_pos_at_msg)
#endif

_Static_assert(sizeof(struct cs_plan) == 48, "cs_plan layout");
_Static_assert(sizeof(union cs_move_msg) == 48, "cs_move_msg layout");
_Static_assert(sizeof(union cs_sweep_msg) == 48, "cs_sweep_msg layout");
_Static_assert(sizeof(struct cs_pos) == 32, "cs_pos layout");
_Static_assert(sizeof(union cs_move_xy_msg) == 24, "cs_move_xy_msg layout");
_Static_assert(sizeof(union cs_pos_at_msg) == 24, "cs_pos_at_msg layout");

// ---- The frame store: one named shared-memory object superd fills, read-only for the rest
// Header, padding to frames_offset (a 4096-byte page multiple), then each slot's 8-bit grey frame.
#define CS_STORE_NAME       "/clearsweep-frames"
// The bytes "CCSTORE1"
#define CS_STORE_MAGIC      UINT64_C(0x3145524F54534343)
#define CS_STORE_VERSION    1
// As lib/tiles' TILES_MAX; the real index has 102 tiles
#define CS_STORE_TILES_MAX  128
// Slots; the full dataset has 1,020 planes
#define CS_STORE_FRAMES_MAX 2048
#define CS_STORE_PAGE       4096

// One per tile number of the whole index.txt (staged's numbering), loaded or not.
struct cs_store_tile {
    // The tile's planes are slots first_slot .. first_slot+planes-1
    int32_t first_slot;
    // 0 if stacks.conf did not list this tile
    int32_t planes;
    // The stack's lowest and highest plane, absolute stage z (µm)
    double  z_min_um;
    double  z_max_um;
};

// One per slot; a tile's slots are in z order, lowest first.
struct cs_store_frame {
    // The plane's absolute stage z (µm), from index.txt
    double  z_um;
    // Tile number
    int32_t tile;
    // Plane number, from index.txt
    int32_t plane;
};

struct cs_store_header {
    uint64_t magic;
    uint32_t version;
    // 0 while loading; 1 written last with a release store, so a loader dying half way leaves a
    // store everyone refuses
    uint32_t ready;
    // Slots in use: 0 .. frame_count-1
    uint32_t frame_count;
    // Tiles in index.txt; entries of tiles[] in use
    uint32_t tile_count;
    // Pixels per row, the same for every frame
    uint32_t width;
    // Rows
    uint32_t height;
    // width x height, in bytes
    uint64_t frame_bytes;
    // Where slot 0's pixels start, in bytes from the first
    uint64_t frames_offset;
    // The object's size in bytes: frames_offset + frame_count x frame_bytes
    uint64_t total_bytes;
    // FNV-1a of index.txt, stacks.conf and every frame file's size and modification time: superd
    // reuses a ready store only if this matches
    uint64_t source_hash;
    struct cs_store_tile  tiles[CS_STORE_TILES_MAX];
    struct cs_store_frame frames[CS_STORE_FRAMES_MAX];
};

_Static_assert(sizeof(struct cs_store_tile) == 24, "cs_store_tile layout");
_Static_assert(sizeof(struct cs_store_frame) == 16, "cs_store_frame layout");
_Static_assert(sizeof(struct cs_store_header) == 64 + 24 * 128 + 16 * 2048,
               "cs_store_header layout");

// ---- camd: the simulated camera

// Frame k is exposed at t0 + k * T; its image is the plane nearest the stage's true z then. No
// reply carries z.

// For focusd, inspectd, superd and csctl; created for root only (mode 0600).
#define CS_PATH_CAM "/dev/cam0"

// camd uses codes 0x20 to 0x2F of the _DCMD_MISC class.
#define CS_CAMD_DCMD_BASE 0x20

// GET_CLOCK: never fails. t0_ns changes when camd restarts, so a reconnecting client asks again;
// period_ns is 1e9 / camd.fps rounded to the nearest ns (33,333,333 ns at 30 fps).
struct cs_clock {
    int64_t t0_ns;
    int64_t period_ns;
};

// Who is asking, for camd's log (the camd-frame client column).
#define CS_CLIENT_FOCUSD   1
#define CS_CLIENT_INSPECTD 2

// CAPTURE_LATEST: the newest frame exposed when camd receives it. Errors EINVAL (bad client or
// padding), ENODATA (tile not in the store), or staged's POS_AT error; no frame and no row then.
struct cs_capture_in {
    // CS_CLIENT_FOCUSD or CS_CLIENT_INSPECTD
    int32_t client;
    // Padding: set to 0
    int32_t zero;
};
struct cs_capture_out {
    // k
    int64_t frame_no;
    // The camera's timestamp: t_k + camd.ts_offset_ms + the frame's seeded jitter, the same for
    // every client
    int64_t t_frame_ns;
    // camd's clock just before it replied, minus the true exposure time t_k
    int64_t age_ns;
    // Frames missed since this connection's previous frame, counted per open() so clients never
    // share a count; 0 on the first frame or the same frame again
    int64_t missed;
    // The frame's pixels: the store's slot number
    int32_t slot;
    // Padding: 0
    int32_t zero;
};
union cs_capture_msg {
    struct cs_capture_in  i;
    struct cs_capture_out o;
};

#ifdef __QNX__
#define CS_DCMD_GET_CLOCK      __DIOF(_DCMD_MISC,  CS_CAMD_DCMD_BASE + 0, struct cs_clock)
#define CS_DCMD_CAPTURE_LATEST __DIOTF(_DCMD_MISC, CS_CAMD_DCMD_BASE + 1, union cs_capture_msg)
// PING: camd answers EOK at once; superd's liveness check. __DION: no data either way.
#define CS_DCMD_PING           __DION(_DCMD_MISC,  CS_CAMD_DCMD_BASE + 2)
#endif

_Static_assert(sizeof(struct cs_clock) == 16, "cs_clock layout");
_Static_assert(sizeof(union cs_capture_msg) == 40, "cs_capture_msg layout");

// ---- focusd: the focus controller

// A name_attach() server, not a resource manager; one AUTOFOCUS at a time, the reply's status
// holds errors.
#define CS_FOCUSD_NAME "clearsweep-focusd"

// Above QNX's I/O message range (_IO_BASE 0x100 to _IO_MAX 0x1FF), which name_open()'s own
// connect message uses, so focusd can tell them apart.
#define CS_FOCUSD_MSG_AUTOFOCUS 0x0400

// Methods, named in the focusd-sweep method column.
// Flow A: z from the timestamp and the plan
#define CS_METHOD_CLEARSWEEP  1
// Flow B: two-point interpolation
#define CS_METHOD_FLOWB       2
// Flow B with the ramp frames dropped
#define CS_METHOD_FLOWB_RAMPS 3
// Flow C: 9 stops around the centre
#define CS_METHOD_STOPGO      4

// Reply status; BUSY and ERROR mean no sweep ran (or it stopped for a reason not the camera's) and
// get no CSV row. OK: the peak was found and the stage made its final upward approach.
#define CS_AF_OK           0
// The peak is at or past the sweep's ends, or the curve is flat
#define CS_AF_EDGE         1
// Too many dark frames, or fewer than 3 frames passed the guard
#define CS_AF_LOW_SIGNAL   2
// camd gone (server-gone error), or 3 late frames in a row
#define CS_AF_CAMERA_FAULT 3
// Another AUTOFOCUS is running; nothing was done
#define CS_AF_BUSY         4
// Bad request or a failure that is not the camera's; see err
#define CS_AF_ERROR        5

struct cs_af_request {
    uint16_t type;
    // Padding: set to 0
    uint16_t zero16;
    // A CS_METHOD_ code
    int32_t  method;
    // The sweep's centre, absolute stage z
    double   z_centre_um;
    // Sweeps run from centre - range/2 up to centre + range/2; must be above 0. Stop-and-go ignores
    // it and stops focusd.stopgo_step_um apart.
    double   z_range_um;
};

struct cs_af_reply {
    // A CS_AF_ code
    int32_t status;
    // CS_AF_ERROR: the error number (for example EINVAL); else 0
    int32_t err;
    // The sweep's number in focusd's CSVs, from 1; 0 if none
    int64_t sweep_id;
    // The fitted peak in commanded z; NaN unless status is OK
    double  peak_z_um;
    // From focusd receiving the request to its reply
    int64_t t_taken_ns;
    // Capture attempts
    int32_t frames_captured;
    // Frames scored
    int32_t frames_used;
    // frames_late + frames_timeout: each counts as one missed frame
    int32_t frames_missed;
    // Frames that came back older than the capture deadline
    int32_t frames_late;
    // Captures whose deadline passed with no reply
    int32_t frames_timeout;
    // Padding: 0
    int32_t zero;
};

_Static_assert(sizeof(struct cs_af_request) == 24, "cs_af_request layout");
_Static_assert(sizeof(struct cs_af_reply) == 56, "cs_af_reply layout");

// ---- camd fault injection: FAULT arms a fault that fires on the after_captures-th focusd capture
// on the tile, so it lands mid-sweep. One FAULT gives at most one fault; a restarted camd has none.

// Crash: abort() while holding that capture, so focusd's request fails at once (server gone).
#define CS_FAULT_CRASH        1
// Reply to the capture, then stop receiving for hang_ns: later requests stay send-blocked.
#define CS_FAULT_HANG_BEFORE  2
// Sleep hang_ns holding the capture unreplied; _NTO_CHF_UNBLOCK keeps focusd reply-blocked past its
// deadline.
#define CS_FAULT_HANG_HOLDING 3

// Tile value that fires on the first matching capture on any tile
#define CS_FAULT_ANY_TILE (-1)

struct cs_fault_in {
    // A CS_FAULT_ code
    int32_t kind;
    // The tile it is armed for (staged's numbering), or CS_FAULT_ANY_TILE
    int32_t tile;
    // How long a hang lasts, 1 ms to 1 hour; 0 for a crash
    int64_t hang_ns;
    // Fire on this many'th focusd capture on the tile, from 1
    int32_t after_captures;
    // Padding: set to 0
    int32_t zero;
};

#ifdef __QNX__
// __DIOT: data only goes to the server. Errors EINVAL for a bad kind, count, hang or padding.
#define CS_DCMD_FAULT __DIOT(_DCMD_MISC, CS_CAMD_DCMD_BASE + 3, struct cs_fault_in)
#endif

_Static_assert(sizeof(struct cs_fault_in) == 24, "cs_fault_in layout");

// ---- superd: supervision

// Replies to WAIT_CAMERA_OK only after a ping sent after the request is answered, restarting camd
// if it misses.
#define CS_SUPERD_NAME "clearsweep-superd"

// Above QNX's I/O message range, as CS_FOCUSD_MSG_AUTOFOCUS.
#define CS_SUPERD_MSG_WAIT_CAMERA_OK 0x0500

struct cs_wait_ok_request {
    uint16_t type;
    // Padding: set to 0
    uint16_t zero16;
    // Padding: set to 0
    int32_t  zero;
};

struct cs_wait_ok_reply {
    // EOK: camd answered a fresh ping; ENODEV: superd gave up restarting camd; EINVAL: bad request
    int32_t  status;
    // Padding: 0
    int32_t  zero;
    // When the fresh ping's answer came back; 0 unless EOK
    int64_t  t_ok_ns;
    // camd restarts so far
    uint64_t restarts;
};

_Static_assert(sizeof(struct cs_wait_ok_request) == 8, "cs_wait_ok_request layout");
_Static_assert(sizeof(struct cs_wait_ok_reply) == 24, "cs_wait_ok_reply layout");

// superd's counters, shared memory written only by superd (mode 0444) with aligned 64-bit stores;
// pings comes first, as the 8 bytes staged, camd and focusd map.
#define CS_PINGS_NAME "/clearsweep-pings"

struct cs_superd_counters {
    // Pings sent since superd started: every CSV's closing line
    uint64_t pings;
    // camd started again after the first start
    uint64_t restarts;
    // The longest any ping waited, answered or not
    int64_t  ping_wait_max_ns;
    // The camd running now; 0 if none
    int64_t  camd_pid;
};

_Static_assert(sizeof(struct cs_superd_counters) == 32, "cs_superd_counters layout");

// ---- The stats ring: focusd's frame and sweep-end records, for httpd; one writer, any readers
// Header, then slot_count slots of record_size bytes. Record n (from 1) goes in slot n % slot_count.
#define CS_STATS_NAME    "/clearsweep-stats"
// The bytes "CCSTATS1"
#define CS_STATS_MAGIC   UINT64_C(0x3153544154534343)
#define CS_STATS_VERSION 1
// A power of two; a whole zea sweep is about 300 frame records
#define CS_STATS_SLOTS   1024

#define CS_STATS_KIND_FRAME     1
#define CS_STATS_KIND_SWEEP_END 2

// One record, as focusd knows it then; never true z.
struct cs_stats_entry {
    // CS_STATS_KIND_
    int32_t kind;
    // A CS_METHOD_ code
    int32_t method;
    // focusd's sweep number; 0 at the end of a request that ended ERROR
    int64_t sweep_id;
    // Frame: camd's frame number k
    int64_t frame_no;
    // Frame: the camera's timestamp, ns
    int64_t t_frame_ns;
    // Frame: focusd's z estimate (commanded z), µm
    double  z_est_um;
    // Frame: the metric's score; NaN if the frame was not scored (dark, ramp or late)
    double  score;
    // Sweep end: the fitted peak, µm; NaN unless status is CS_AF_OK
    double  peak_z_um;
    // Sweep end: from focusd receiving the request to its reply, ns
    int64_t t_taken_ns;
    // Sweep end: a CS_AF_ code
    int32_t status;
    int32_t frames_used;
    int32_t frames_missed;
    // Padding: 0
    int32_t zero;
};

struct cs_stats_slot {
    // 2n - 1 while record n is being written, 2n once it is whole; 0 if never written
    _Atomic uint64_t seq;
    struct cs_stats_entry e;
};

struct cs_stats_header {
    uint64_t magic;
    uint32_t version;
    // CS_STATS_SLOTS when focusd made it; a reader uses this value
    uint32_t slot_count;
    // sizeof(struct cs_stats_slot)
    uint32_t record_size;
    // Padding: 0
    uint32_t zero;
    // Records written so far: the newest is record write_count
    _Atomic uint64_t write_count;
    // Padding to 64 bytes: 0
    uint64_t pad[4];
};

_Static_assert(sizeof(struct cs_stats_entry) == 80, "cs_stats_entry layout");
_Static_assert(sizeof(struct cs_stats_slot) == 88, "cs_stats_slot layout");
_Static_assert(sizeof(struct cs_stats_header) == 64, "cs_stats_header layout");
_Static_assert((CS_STATS_SLOTS & (CS_STATS_SLOTS - 1)) == 0, "CS_STATS_SLOTS power of two");

#endif
