/*
 * clearsweep.h: every devctl() command number and message layout, shared by all ClearSweep
 * processes (docs/plan.md, "Code layout"). One section per server; each task adds its own
 * section, and changing an entry another task created needs the owner's approval.
 *
 * devctl() ("device control") is how a client gives a resource manager a command that is not a
 * plain read or write: devctl(fd, command, &buffer, sizeof buffer, NULL). The QNX library sends
 * the buffer to the server as one message and copies the server's answer back into the same
 * buffer, so each command below has one union: the client fills .i, the server answers in .o.
 * devctl() returns EOK (0) or an error number (it does not set errno).
 *
 * Units everywhere: times are nanoseconds as int64_t, read from clock_gettime(CLOCK_MONOTONIC)
 * in the guest (a clock that only counts forward from boot and is never set back), so times from
 * different processes can be compared directly. z is micrometres (um) as double, absolute stage
 * height (docs/plan.md, "Every tile sits at its real stage height"). One motor step is
 * staged.step_um, default 0.05 um (docs/notes/decisions.md); a reported z is always a whole
 * number of steps.
 *
 * Every struct has a fixed size (checked below) with explicit padding fields, which senders set
 * to 0, so host and guest code agree byte for byte.
 */
#ifndef CLEARSWEEP_H
#define CLEARSWEEP_H

#include <stdint.h>

#ifdef __QNX__
#include <devctl.h>   /* __DIOF / __DIOTF: build a devctl command number (QNX only) */
#endif

/* ============================================================================================
 * staged: the simulated focus stage (task 10)
 * ============================================================================================
 *
 * Tiles. A tile is one recorded focal stack, identified by its number in this list, counting
 * from 0:
 *   1. the blood-smear tiles of tile_example, sorted by tile_y, then by tile_x (as numbers);
 *   2. zea/8 (counted as one tile);
 *   3. USAF/11 (counted as one tile).
 * With the full dataset that is 0..99 for the blood tiles, 100 for zea/8, 101 for USAF/11.
 * This is exactly the numbering of tools/analyse.py (class References) and of lib/tiles, which
 * staged uses to read the frames' index.txt; tests/test_tiles.c and
 * tools/test_tile_numbering.py check the two against the same fixture.
 *
 * Two paths, so that file permissions and secpol can keep the true position from the
 * controller (docs/plan.md, "staged has two paths"; CLAUDE.md hard rule 4):
 */
#define CS_PATH_FOCUS     "/dev/focus"
/* /dev/focus: moves, the commanded plan and reported z. Intended access: focusd (MOVE, SWEEP,
 * GET_POS) and scand (MOVE_XY, GET_POS) only. Enforcing that (secpol, file permissions) is a
 * later task; until then staged creates the path for root only (mode 0600). */

#define CS_PATH_FOCUS_SIM "/dev/focus_sim"
/* /dev/focus_sim: the true z and tile at a time t. Intended access: camd only, to pick which
 * image was exposed; nothing else may open it. Enforced by a later task, as above; until then
 * root only (mode 0600). */

/* staged's command numbers use codes 0x10 to 0x1F of the _DCMD_MISC class. */
#define CS_STAGED_DCMD_BASE 0x10

/*
 * The commanded plan of one z move, as MOVE and SWEEP return it: what an open-loop controller
 * knows. It assumes the motion starts at t0_ns, the moment staged handled the command; the true
 * motion may start later (staged.cmd_delay_ms), and the reply never says so.
 * The commanded z at any time t is lib/motion's motion_move_z_at() of the move that
 * motion_move_plan(t0_ns, z0_um, z1_um, speed_um_s, accel_um_s2) builds: speed up at accel,
 * cruise at speed, slow down at accel (a triangle when the move is too short), or, with
 * accel_um_s2 = 0 ("no ramp", the firmware default), full speed from start to end.
 */
struct cs_plan {
    int64_t t0_ns;        /* commanded start: when staged handled the command */
    int64_t t_end_ns;     /* commanded end; a new z command before it gets EBUSY */
    double  z0_um;        /* start z: the previous move's target */
    double  z1_um;        /* target z */
    double  speed_um_s;   /* top speed of this move */
    double  accel_um_s2;  /* the stage's acceleration (staged.accel_um_s2); 0 = no ramp */
};

/* MOVE: move to z_target_um. Errors: EBUSY (a z move or an XY move has not ended yet),
 * EINVAL (target not finite or beyond +-100000 um; speed below 0, not finite, or above the
 * stage's top speed staged.speed_um_s). */
struct cs_move_in {
    double z_target_um;
    double speed_um_s;    /* 0 = the stage's top speed, staged.speed_um_s */
};
union cs_move_msg {
    struct cs_move_in i;
    struct cs_plan    o;
};

/* SWEEP: the scored move of a sweep, from z_start_um to z_end_um. The stage must already be at
 * z_start_um (the last move's target, to within 1e-6 um), as after focusd's backlash take-up;
 * SWEEP does not move it there. staged logs it as kind "sweep". Errors: as MOVE, and EINVAL if
 * the stage is not at z_start_um. */
struct cs_sweep_in {
    double z_start_um;
    double z_end_um;
    double speed_um_s;    /* 0 = the stage's top speed, staged.speed_um_s */
    double zero;          /* padding: set to 0 */
};
union cs_sweep_msg {
    struct cs_sweep_in i;
    struct cs_plan     o;
};

/* GET_POS: the time now and the reported z then: the commanded z rounded to the nearest whole
 * step, all an open-loop stepper controller knows. Sends nothing. Never fails. */
struct cs_pos {
    int64_t t_ns;           /* when staged read the clock for this answer */
    double  z_reported_um;  /* commanded z at t_ns, rounded to a whole number of steps */
    double  step_um;        /* the step size (staged.step_um) */
    int32_t tile;           /* the current tile (the last MOVE_XY's, once it has arrived) */
    int32_t zero;           /* padding: 0 */
};

/* MOVE_XY: move sideways to a tile. Modelled only as a fixed delay, staged.xy_delay_ms
 * (ASSUMPTION; docs/plan.md, "The current tile lives in staged"): staged answers when the delay
 * has passed, and the new tile counts from that moment (t_arrive_ns) on; before it, POS_AT
 * still reports the old tile. z does not change. A move to the tile the stage is already on
 * has no delay. Errors: EBUSY (a z move or an XY move has not ended yet), EINVAL (no such
 * tile), EINTR (the client was unblocked, for example by a signal or a TimerTimeout(), before
 * the delay ended; the stage still arrives at the new tile at t_arrive_ns). */
struct cs_move_xy_in {
    int32_t tile;
    int32_t zero;           /* padding: set to 0 */
};
struct cs_move_xy_out {
    int64_t t_cmd_ns;       /* when staged handled the command */
    int64_t t_arrive_ns;    /* t_cmd_ns + the XY delay: the new tile counts from here on */
    int32_t tile;
    int32_t zero;           /* padding: 0 */
};
union cs_move_xy_msg {
    struct cs_move_xy_in  i;
    struct cs_move_xy_out o;
};

/* POS_AT (on /dev/focus_sim only): the true z and the tile at time t_ns. True z is the
 * commanded path delayed by staged.cmd_delay_ms, with backlash and the run's drift. t_ns must
 * not be later than now (staged's clock when it handles the command), nor older than the
 * moves staged still keeps (lib/motion keeps the last 4). Errors: ERANGE for either. */
struct cs_pos_at_in {
    int64_t t_ns;
};
struct cs_pos_at_out {
    int64_t t_ns;           /* the time asked about */
    double  true_z_um;      /* true z at t_ns */
    int32_t tile;           /* the tile at t_ns */
    int32_t zero;           /* padding: 0 */
};
union cs_pos_at_msg {
    struct cs_pos_at_in  i;
    struct cs_pos_at_out o;
};

#ifdef __QNX__
/* __DIOTF: data goes to the server and comes back; __DIOF: data only comes back. */
#define CS_DCMD_MOVE    __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 0, union cs_move_msg)
#define CS_DCMD_SWEEP   __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 1, union cs_sweep_msg)
#define CS_DCMD_GET_POS __DIOF(_DCMD_MISC,  CS_STAGED_DCMD_BASE + 2, struct cs_pos)
#define CS_DCMD_MOVE_XY __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 3, union cs_move_xy_msg)
/* On /dev/focus_sim only; refused (ENOTTY) on /dev/focus, and the four above are refused on
 * /dev/focus_sim. */
#define CS_DCMD_POS_AT  __DIOTF(_DCMD_MISC, CS_STAGED_DCMD_BASE + 4, union cs_pos_at_msg)
#endif

_Static_assert(sizeof(struct cs_plan) == 48, "cs_plan layout");
_Static_assert(sizeof(union cs_move_msg) == 48, "cs_move_msg layout");
_Static_assert(sizeof(union cs_sweep_msg) == 48, "cs_sweep_msg layout");
_Static_assert(sizeof(struct cs_pos) == 32, "cs_pos layout");
_Static_assert(sizeof(union cs_move_xy_msg) == 24, "cs_move_xy_msg layout");
_Static_assert(sizeof(union cs_pos_at_msg) == 24, "cs_pos_at_msg layout");

/* ============================================================================================
 * The frame store: shared memory that superd fills and everyone else maps read-only (task 11)
 * ============================================================================================
 *
 * docs/plan.md, "Frames sit in shared memory, built once by superd". superd's loader reads
 * stacks.conf (which stacks to load) and the frames' index.txt, then creates one named
 * shared-memory object (shm_open(), a block of RAM with a name, like a file that lives only in
 * memory) and copies every listed plane's pixels into it. camd, focusd and inspectd map it
 * read-only (mmap(PROT_READ)): they all see the same bytes and nothing is copied per frame. A
 * CAPTURE_LATEST reply names a frame only by its slot number.
 *
 * The object, from its first byte:
 *   struct cs_store_header      (fixed size, below)
 *   padding up to frames_offset (a multiple of 4096, the page size)
 *   slot 0's pixels, slot 1's pixels, ... each frame_bytes long: width x height bytes, 8-bit
 *       grey, row by row from the top (the converter's frame format, index.txt's header)
 * lib/store builds and checks it; read it only through lib/store's functions or after
 * store_check() has accepted it.
 *
 * The ready flag is written last, after every other byte, with a release store; readers load
 * it with an acquire load and refuse the store unless it is 1. So a loader that dies half way
 * leaves a store that everyone refuses, never one that looks complete.
 */
#define CS_STORE_NAME       "/clearsweep-frames"   /* superd's default object name */
#define CS_STORE_MAGIC      UINT64_C(0x3145524F54534343)   /* the bytes "CCSTORE1" */
#define CS_STORE_VERSION    1
#define CS_STORE_TILES_MAX  128    /* as lib/tiles' TILES_MAX; the real index has 102 tiles */
#define CS_STORE_FRAMES_MAX 2048   /* slots; the full dataset has 1,020 planes */
#define CS_STORE_PAGE       4096

/* One per tile number, in lib/tiles' numbering of the whole index.txt (the numbering staged
 * reports in POS_AT), whether or not the tile was loaded. */
struct cs_store_tile {
    int32_t first_slot;     /* the tile's planes are slots first_slot .. first_slot+planes-1 */
    int32_t planes;         /* 0 if stacks.conf did not list this tile */
    double  z_min_um;       /* the stack's lowest and highest plane (absolute stage z); a */
    double  z_max_um;       /* true z outside [z_min_um, z_max_um] is "out of stack" */
};

/* One per slot. Within a tile, slots are in order of z, lowest first. */
struct cs_store_frame {
    double  z_um;           /* the plane's absolute stage z, from index.txt */
    int32_t tile;           /* tile number */
    int32_t plane;          /* plane number, from index.txt */
};

struct cs_store_header {
    uint64_t magic;          /* CS_STORE_MAGIC */
    uint32_t version;        /* CS_STORE_VERSION */
    uint32_t ready;          /* 0 while loading; 1, written last */
    uint32_t frame_count;    /* slots in use: 0 .. frame_count-1 */
    uint32_t tile_count;     /* tiles in index.txt; entries in tiles[] in use */
    uint32_t width;          /* pixels per row, the same for every frame */
    uint32_t height;         /* rows */
    uint64_t frame_bytes;    /* width x height */
    uint64_t frames_offset;  /* where slot 0's pixels start, from the first byte */
    uint64_t total_bytes;    /* the object's size: frames_offset + frame_count x frame_bytes */
    uint64_t source_hash;    /* FNV-1a hash of index.txt's and stacks.conf's text, and (task 13)
                                every loaded frame file's size and modification time: superd
                                reuses a ready store only if this matches (see src/superd/) */
    struct cs_store_tile  tiles[CS_STORE_TILES_MAX];
    struct cs_store_frame frames[CS_STORE_FRAMES_MAX];
};

_Static_assert(sizeof(struct cs_store_tile) == 24, "cs_store_tile layout");
_Static_assert(sizeof(struct cs_store_frame) == 16, "cs_store_frame layout");
_Static_assert(sizeof(struct cs_store_header) == 64 + 24 * 128 + 16 * 2048,
               "cs_store_header layout");

/* ============================================================================================
 * camd: the simulated camera (task 11)
 * ============================================================================================
 *
 * docs/plan.md, "camd runs a frame clock and knows nothing about position". Frame k is exposed
 * at t_k = t0 + k x T, whatever any software is doing. Its image is the plane of the current
 * tile's stack nearest the stage's TRUE z at t_k, which camd asks staged for (POS_AT on
 * /dev/focus_sim). Nothing camd sends back carries z, and whether the true z was outside the
 * stack goes only into camd's own log (CLAUDE.md, hard rule 4).
 */
#define CS_PATH_CAM "/dev/cam0"
/* Intended access: focusd and inspectd (GET_CLOCK, CAPTURE_LATEST), superd (PING), csctl
 * (FAULT, task 13). Until secpol and permissions are set up (a later task) camd creates the
 * path for root only (mode 0600), as staged does. */

/* camd's command numbers use codes 0x20 to 0x2F of the _DCMD_MISC class. */
#define CS_CAMD_DCMD_BASE 0x20

/* GET_CLOCK: the frame clock. Sends nothing. Never fails. t0_ns is the CLOCK_MONOTONIC time
 * at which this camd started; it changes when camd is restarted, so a client that reconnects
 * asks again (plan: "Clients reconnect only when camd is gone"). period_ns is T, a whole number
 * of ns: 1e9 / camd.fps, rounded to the nearest ns (33,333,333 ns at 30 fps). Frame k's true
 * exposure time is exactly t0_ns + k x period_ns. */
struct cs_clock {
    int64_t t0_ns;
    int64_t period_ns;
};

/* Who is asking, for camd's log (the camd-frame format's client column). */
#define CS_CLIENT_FOCUSD   1
#define CS_CLIENT_INSPECTD 2

/* CAPTURE_LATEST: the newest frame exposed by the time camd receives the request: frame
 * k = floor((now - t0_ns) / period_ns).
 * Errors: EINVAL (client is not one of the CS_CLIENT_ codes, or zero is not 0); ENODATA (the
 * stage's tile at t_k is not in the frame store: stacks.conf did not list it); any error
 * staged gave for POS_AT (for example ERANGE). No frame and no log row on an error.
 *
 * The missed count is kept per open connection (per file descriptor that open() returned), so
 * one client's requests never change another's count (plan: "camd counts missed frames per
 * client"): on a connection's first frame it is 0; after that it is k - (that connection's
 * previous frame number) - 1, and 0 if k is the same frame again. */
struct cs_capture_in {
    int32_t client;          /* CS_CLIENT_FOCUSD or CS_CLIENT_INSPECTD */
    int32_t zero;            /* padding: set to 0 */
};
struct cs_capture_out {
    int64_t frame_no;        /* k */
    int64_t t_frame_ns;      /* the camera's timestamp for frame k: t_k + camd.ts_offset_ms +
                                that frame's seeded jitter (the same for every client) */
    int64_t age_ns;          /* camd's clock just before it replied, minus t_k (the true
                                exposure time, not the timestamp) */
    int64_t missed;          /* frames this connection missed since its previous frame */
    int32_t slot;            /* the frame's pixels: the store's slot number */
    int32_t zero;            /* padding: 0 */
};
union cs_capture_msg {
    struct cs_capture_in  i;
    struct cs_capture_out o;
};

#ifdef __QNX__
/* __DION: no data either way. */
#define CS_DCMD_GET_CLOCK      __DIOF(_DCMD_MISC,  CS_CAMD_DCMD_BASE + 0, struct cs_clock)
#define CS_DCMD_CAPTURE_LATEST __DIOTF(_DCMD_MISC, CS_CAMD_DCMD_BASE + 1, union cs_capture_msg)
/* PING: camd answers EOK at once (superd's liveness check, task 13). */
#define CS_DCMD_PING           __DION(_DCMD_MISC,  CS_CAMD_DCMD_BASE + 2)
#endif

_Static_assert(sizeof(struct cs_clock) == 16, "cs_clock layout");
_Static_assert(sizeof(union cs_capture_msg) == 40, "cs_capture_msg layout");

/* ============================================================================================
 * focusd: the focus controller (task 12)
 * ============================================================================================
 *
 * docs/plan.md, "focusd uses a fixed-priority channel", "focusd takes one request at a time",
 * "Flow A", "Flow B", "Flow C". focusd is not a resource manager: it registers a name with
 * name_attach() (the process manager then lists it under /dev/name/local/), a client finds it
 * with name_open(CS_FOCUSD_NAME, 0) and sends one AUTOFOCUS message with MsgSend(), staying
 * blocked until the reply comes. The reply always carries a struct cs_af_reply (MsgSend()
 * returns 0); errors are in its status, never in MsgSend()'s own return value.
 *
 * One request at a time: an AUTOFOCUS that arrives while another is running gets status BUSY
 * at once, with nothing else done.
 */
#define CS_FOCUSD_NAME "clearsweep-focusd"

/* The message type, the first 16 bits of the request. It lies above QNX's I/O message range
 * (_IO_BASE 0x100 to _IO_MAX 0x1FF, <sys/iomsg.h>), which name_open() itself uses for its
 * connect message, so focusd can tell the two apart. */
#define CS_FOCUSD_MSG_AUTOFOCUS 0x0400

/* Methods (the focusd-sweep format's method column gives each one's name). */
#define CS_METHOD_CLEARSWEEP  1   /* "clearsweep":  Flow A, z from the timestamp and the plan */
#define CS_METHOD_FLOWB       2   /* "flowb":       Flow B, two-point interpolation */
#define CS_METHOD_FLOWB_RAMPS 3   /* "flowb_ramps": Flow B with the ramp frames dropped */
#define CS_METHOD_STOPGO      4   /* "stopgo":      Flow C, 9 stops around the centre */

/* Reply status. The first four are the focusd-sweep format's status values; BUSY and ERROR
 * mean no sweep was run (or it was abandoned for a reason that is not the camera's), and get
 * no row in focusd's CSVs. */
#define CS_AF_OK           0   /* peak found; the stage has made its final upward approach */
#define CS_AF_EDGE         1   /* the peak is at or past the sweep's ends, or the curve is flat */
#define CS_AF_LOW_SIGNAL   2   /* too many dark frames, or fewer than 3 frames passed the guard */
#define CS_AF_CAMERA_FAULT 3   /* camd gone (server-gone error), or 3 late frames in a row */
#define CS_AF_BUSY         4   /* another AUTOFOCUS is running; nothing was done */
#define CS_AF_ERROR        5   /* bad request or a failure that is not the camera's; see err */

struct cs_af_request {
    uint16_t type;          /* CS_FOCUSD_MSG_AUTOFOCUS */
    uint16_t zero16;        /* padding: set to 0 */
    int32_t  method;        /* a CS_METHOD_ code */
    double   z_centre_um;   /* the sweep's centre, absolute stage z */
    double   z_range_um;    /* the sweep methods sweep from centre - range/2 up to centre +
                               range/2; must be above 0. Stop-and-go takes its 9 stops around
                               the centre, focusd.stopgo_step_um apart, and does not use it. */
};

struct cs_af_reply {
    int32_t status;          /* a CS_AF_ code */
    int32_t err;             /* CS_AF_ERROR: the error number (for example EINVAL); else 0 */
    int64_t sweep_id;        /* the sweep's number in focusd's CSVs, from 1; 0 if none */
    double  peak_z_um;       /* the fitted peak in commanded z; NaN unless status is OK */
    int64_t t_taken_ns;      /* from focusd receiving the request to its reply */
    int32_t frames_captured; /* capture attempts */
    int32_t frames_used;     /* frames scored */
    int32_t frames_missed;   /* frames_late + frames_timeout: each counts as one missed frame */
    int32_t frames_late;     /* frames that came back older than the capture deadline */
    int32_t frames_timeout;  /* captures whose deadline passed with no reply */
    int32_t zero;            /* padding: 0 */
};

_Static_assert(sizeof(struct cs_af_request) == 24, "cs_af_request layout");
_Static_assert(sizeof(struct cs_af_reply) == 56, "cs_af_reply layout");

/* ============================================================================================
 * camd: fault injection (task 13)
 * ============================================================================================
 *
 * docs/plan.md, "Fault injection for the demo", "Camera crash", "Camera hang". csctl sends
 * FAULT to camd on /dev/cam0 (with a TimerTimeout() deadline, as every message to camd). camd
 * answers EOK at once and ARMS the fault; it does not fire yet. It fires during focusd's
 * sweep: on the after_captures-th CAPTURE_LATEST from focusd (client CS_CLIENT_FOCUSD) whose
 * stage tile (camd's POS_AT answer) is the armed tile. So the fault always lands in the middle
 * of a sweep on that tile, whatever the timing of the scan. Then:
 *   CS_FAULT_CRASH         camd writes its fault_start row and calls abort() while it holds
 *                          that capture: focusd's request fails at once (server gone).
 *   CS_FAULT_HANG_BEFORE   camd replies to that capture as usual, writes its fault_start row,
 *                          then does not receive the next message for hang_ns: later requests
 *                          stay send-blocked, so their own deadlines free them.
 *   CS_FAULT_HANG_HOLDING  camd writes its fault_start row and sleeps hang_ns while it holds
 *                          that capture, unreplied: focusd stays reply-blocked even past its
 *                          deadline (camd's channel has _NTO_CHF_UNBLOCK), until camd replies
 *                          or dies (plan, "Camera hang", "One exception").
 * A hang that ends before superd kills camd simply carries on. The fault_start row goes to
 * camd's own fault-log file (docs/results-format.md, "Format fault-log") and is flushed before
 * the crash or the hang. An armed fault lives only in that camd: a restarted camd has none, so
 * one FAULT gives at most one fault. A second FAULT replaces an armed one.
 * Errors: EINVAL (unknown kind, after_captures below 1, hang_ns not 1 ms to 1 hour for a hang,
 * a padding field not 0).
 */
#define CS_FAULT_CRASH        1   /* "crash", the fault-log detail and csctl.fault value */
#define CS_FAULT_HANG_BEFORE  2   /* "hang_before" */
#define CS_FAULT_HANG_HOLDING 3   /* "hang_holding" */

#define CS_FAULT_ANY_TILE (-1)    /* tile: fire on the first matching capture on any tile */

struct cs_fault_in {
    int32_t kind;            /* a CS_FAULT_ code */
    int32_t tile;            /* the tile (staged's numbering) it is armed for, or
                                CS_FAULT_ANY_TILE */
    int64_t hang_ns;         /* how long a hang lasts; 0 for a crash */
    int32_t after_captures;  /* fire on this many'th focusd capture on the tile, from 1 */
    int32_t zero;            /* padding: set to 0 */
};

#ifdef __QNX__
/* __DIOT: data only goes to the server. */
#define CS_DCMD_FAULT __DIOT(_DCMD_MISC, CS_CAMD_DCMD_BASE + 3, struct cs_fault_in)
#endif

_Static_assert(sizeof(struct cs_fault_in) == 24, "cs_fault_in layout");

/* ============================================================================================
 * superd: supervision (task 13)
 * ============================================================================================
 *
 * docs/plan.md, "superd is camd's parent", "superd has one loop and two helper threads",
 * "Camera crash" step 4. superd registers CS_SUPERD_NAME with name_attach(), as focusd does;
 * scand finds it with name_open() and sends WAIT_CAMERA_OK with MsgSend(). superd replies only
 * after a ping it SENT AFTER the request arrived has been answered: never from an older ping.
 * If that ping misses its deadline, superd kills camd, starts a new one and replies once the
 * new one answers a ping. The reply always carries a struct cs_wait_ok_reply (MsgSend()
 * returns 0).
 */
#define CS_SUPERD_NAME "clearsweep-superd"

/* Above QNX's I/O message range, as CS_FOCUSD_MSG_AUTOFOCUS. */
#define CS_SUPERD_MSG_WAIT_CAMERA_OK 0x0500

struct cs_wait_ok_request {
    uint16_t type;          /* CS_SUPERD_MSG_WAIT_CAMERA_OK */
    uint16_t zero16;        /* padding: set to 0 */
    int32_t  zero;          /* padding: set to 0 */
};

struct cs_wait_ok_reply {
    int32_t  status;        /* EOK: camd answered a fresh ping; ENODEV: superd has given up
                               restarting camd (it failed to start too often); EINVAL: a bad
                               request */
    int32_t  zero;          /* padding: 0 */
    int64_t  t_ok_ns;       /* when the fresh ping's answer came back; 0 unless EOK */
    uint64_t restarts;      /* camd restarts so far */
};

_Static_assert(sizeof(struct cs_wait_ok_request) == 8, "cs_wait_ok_request layout");
_Static_assert(sizeof(struct cs_wait_ok_reply) == 24, "cs_wait_ok_reply layout");

/*
 * superd's counters: a small named shared-memory object (docs/results-format.md, "The ping
 * count"; docs/notes/decisions.md). superd creates it (mode 0444) and is the only writer; every
 * other process maps it read-only. pings comes first, so the first 8 bytes are the ping count:
 * the layout staged, camd and focusd read (each maps only those 8 bytes). Each field is written
 * with one aligned 64-bit store, so a reader never sees half a value.
 */
#define CS_PINGS_NAME "/clearsweep-pings"   /* superd's default object name */

struct cs_superd_counters {
    uint64_t pings;             /* pings sent since superd started: every CSV's closing line */
    uint64_t restarts;          /* camd started again after the first start */
    int64_t  ping_wait_max_ns;  /* the longest any ping waited, answered or not */
    int64_t  camd_pid;          /* the camd running now; 0 if none */
};

_Static_assert(sizeof(struct cs_superd_counters) == 32, "cs_superd_counters layout");

#endif /* CLEARSWEEP_H */
