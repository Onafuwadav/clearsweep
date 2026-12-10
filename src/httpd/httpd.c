// Dashboard server: the page, /status and /stream from the stats ring, progress and counters, and
// POST /autofocus to focusd; one thread on plain sockets, one log line per request on stdout.

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "clearsweep.h"
#include "../../lib/http/http.h"
#include "../../lib/scan/scan.h"
#include "../../lib/stats/stats.h"
#include "../../lib/sweep/sweep.h"

// Below every loop process: inspectd 20, scand 30, focusd 50, superd 60
#define HTTPD_PRIO       15
#define DEFAULT_PORT     8080
#define MAX_CLIENTS      4
#define MS               INT64_C(1000000)
// The stream's ring poll and the main loop's tick
#define TICK_NS          (100 * MS)
// A status event on the stream this often
#define STATUS_EVERY_NS  (1000 * MS)
// A request must arrive whole within this of the connection opening
#define READ_TIMEOUT_NS  (5000 * MS)
// A reply must be taken by the browser within this, or the connection is dropped
#define WRITE_TIMEOUT_NS (10000 * MS)
// A stream whose buffer stays full this long is taken to be dead and closed
#define STALL_NS         (10000 * MS)
// ASSUMPTION: focusd replies to AUTOFOCUS within 60000 ms: a sweep plus its camera reconnect wait.
#define AF_DEADLINE_NS   (60000 * MS)
// After the deadline the helper process gets this long to report before it is killed
#define AF_GRACE_NS      (2000 * MS)
// Per-connection reply buffer; for a stream it bounds what waits for a slow browser
#define OUT_MAX          65536
// The page must fit in one reply with its header
#define PAGE_MAX         (OUT_MAX - 512)
// Tile rows shown in the recent-tiles table
#define RECENT_ROWS      10
// The tail of scand-tile.csv read for them, bytes
#define TILE_TAIL_BYTES  16384

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("httpd: ", stdout);
    vprintf(fmt, ap);
    fputc('\n', stdout);
    va_end(ap);
}

// ---- inputs: a shared-memory object that may come and go, the page, progress and tile rows

struct shm_view {
    const char *name;
    void       *p;
    size_t      len;
    dev_t       dev;
    ino_t       ino;
};

// Maps v->name read-only if it is not mapped, or maps it again if the name now holds a new object
// (its maker restarted); unmaps it if the name is gone. Returns 1 if the mapping changed.
static int view_refresh(struct shm_view *v, size_t min_len)
{
    int fd = shm_open(v->name, O_RDONLY, 0);
    struct stat st;
    if (fd != -1 && (fstat(fd, &st) != 0 || st.st_size < (off_t)min_len)) {
        close(fd);
        fd = -1;
    }
    if (fd != -1 && v->p && st.st_dev == v->dev && st.st_ino == v->ino) {
        close(fd);
        return 0;
    }
    int changed = v->p != NULL;
    if (v->p)
        munmap(v->p, v->len);
    v->p = NULL;
    if (fd == -1)
        return changed;
    void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED)
        return changed;
    v->p = p;
    v->len = (size_t)st.st_size;
    v->dev = st.st_dev;
    v->ino = st.st_ino;
    return 1;
}

static struct shm_view ring_view = { CS_STATS_NAME, NULL, 0, 0, 0 };
static struct shm_view counters_view = { CS_PINGS_NAME, NULL, 0, 0, 0 };

static const struct cs_stats_header *ring(void)
{
    if (!ring_view.p || stats_ring_check(ring_view.p, ring_view.len) != STATS_OK)
        return NULL;
    return ring_view.p;
}

static char page[PAGE_MAX];
static size_t page_len;
static const char *progress_path;
// scand's log folder joined with the fixed name scand-tile.csv, at start
static char tile_csv[1024];

// Copies src into dst (len bytes with its NUL), keeping only characters safe in a JSON string
// with no escapes; anything else becomes '?'.
static void safe_text(char *dst, size_t len, const char *src)
{
    size_t k = 0;
    for (; src[k] && k + 1 < len; k++) {
        char c = src[k];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                 c == '_' || c == '-' || c == '.' || c == '/';
        dst[k] = ok ? c : '?';
    }
    dst[k] = '\0';
}

// A bounded writer into a fixed buffer; once full it stays full and later writes are dropped.
struct out {
    char  *b;
    size_t cap, n;
    int    full;
};

static void put(struct out *o, const char *fmt, ...)
{
    if (o->full)
        return;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(o->b + o->n, o->cap - o->n, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= o->cap - o->n) {
        o->full = 1;
        return;
    }
    o->n += (size_t)w;
}

// A double as JSON: null if not finite.
static void put_num(struct out *o, double v)
{
    if (isfinite(v))
        put(o, "%.6f", v);
    else
        put(o, "null");
}

// Reads at most len-1 bytes of path into buf, NUL-terminated; returns the count, or -1.
static long read_small(const char *path, char *buf, size_t len)
{
    int fd = open(path, O_RDONLY);
    if (fd == -1)
        return -1;
    long n = 0;
    for (;;) {
        ssize_t r = read(fd, buf + n, len - 1 - (size_t)n);
        if (r <= 0)
            break;
        n += r;
        if ((size_t)n >= len - 1)
            break;
    }
    close(fd);
    buf[n] = '\0';
    return n;
}

// Takes a scand-tile row (cut into fields, at least the first 11 columns) and writes it as a JSON
// object; returns 0, or -1 if a field is not what the format says (the row is then skipped).
static int put_tile_row(struct out *o, char **f, int nf)
{
    char *end;
    long long pos = strtoll(f[0], &end, 10);
    if (*end || end == f[0])
        return -1;
    long long tile = strtoll(f[1], &end, 10);
    if (*end || end == f[1])
        return -1;
    long long attempt = strtoll(f[2], &end, 10);
    if (*end || end == f[2])
        return -1;
    double peak = NAN, offset = NAN;
    if (f[8][0]) {
        peak = strtod(f[8], &end);
        if (*end)
            return -1;
    }
    if (nf >= 12 && f[11][0]) {
        offset = strtod(f[11], &end);
        if (*end)
            return -1;
    }
    char reason[32], status[32], result[32];
    safe_text(reason, sizeof reason, f[3]);
    safe_text(status, sizeof status, f[7]);
    safe_text(result, sizeof result, f[9]);
    put(o, "{\"pos\":%lld,\"tile\":%lld,\"attempt\":%lld,\"reason\":\"%s\",\"status\":\"%s\","
        "\"result\":\"%s\",\"peak_z_um\":", pos, tile, attempt, reason, status, result);
    put_num(o, peak);
    put(o, ",\"centre_offset_um\":");
    put_num(o, offset);
    put(o, "}");
    return 0;
}

// Writes the last RECENT_ROWS rows of scand-tile.csv as a JSON array, oldest first ([] if none).
static void put_recent_tiles(struct out *o)
{
    static char buf[TILE_TAIL_BYTES + 1];
    put(o, "[");
    int fd = tile_csv[0] ? open(tile_csv, O_RDONLY) : -1;
    long n = 0;
    off_t from = 0;
    if (fd != -1) {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_size > TILE_TAIL_BYTES)
            from = st.st_size - TILE_TAIL_BYTES;
        if (lseek(fd, from, SEEK_SET) == from) {
            ssize_t r;
            while (n < TILE_TAIL_BYTES && (r = read(fd, buf + n, TILE_TAIL_BYTES - n)) > 0)
                n += r;
        }
        close(fd);
    }
    buf[n] = '\0';
    // Line starts, newest last; the first line is cut short if reading began mid-file.
    char *lines[RECENT_ROWS];
    int nl = 0;
    char *p = buf;
    if (from > 0) {
        p = strchr(buf, '\n');
        p = p ? p + 1 : buf + n;
    }
    while (*p) {
        char *e = strchr(p, '\n');
        if (!e)
            // A line still being written: never, as scand replaces the whole file, but be safe
            break;
        *e = '\0';
        if (p[0] != '#' && strncmp(p, "scan_pos,", 9) != 0 && p[0] != '\0') {
            if (nl == RECENT_ROWS) {
                memmove(lines, lines + 1, sizeof lines[0] * (RECENT_ROWS - 1));
                nl--;
            }
            lines[nl++] = p;
        }
        p = e + 1;
    }
    int first = 1;
    for (int i = 0; i < nl; i++) {
        char *f[16];
        int nf = 0;
        char *q = lines[i];
        f[nf++] = q;
        while ((q = strchr(q, ',')) && nf < 16) {
            *q++ = '\0';
            f[nf++] = q;
        }
        if (nf < 11 || q)
            continue;
        size_t mark = o->n;
        if (!first)
            put(o, ",");
        if (put_tile_row(o, f, nf) != 0) {
            o->n = mark;
            continue;
        }
        first = 0;
    }
    put(o, "]");
}

// The last /autofocus result as a JSON object, or empty if none yet
static char last_af[512];

// Writes the status object: scan progress and recent tiles, superd's counters, the ring's write
// counter and the last autofocus result; a part with nothing to read is null.
static void put_status(struct out *o)
{
    static char text[4096];
    struct scan_progress prog;
    char err[SCAN_ERR_LEN];
    put(o, "{\"scan\":");
    if (progress_path && read_small(progress_path, text, sizeof text) >= 0 &&
        scan_progress_parse(&prog, text, err, sizeof err) == SCAN_OK) {
        char stack[TILES_STACK_LEN], method[32];
        safe_text(stack, sizeof stack, prog.stack);
        safe_text(method, sizeof method, prog.method);
        put(o, "{\"next_pos\":%d,\"tiles\":%d,\"stack\":\"%s\",\"method\":\"%s\",\"recent\":",
            prog.next_pos, prog.tiles, stack, method);
        put_recent_tiles(o);
        put(o, "}");
    } else {
        put(o, "null");
    }
    put(o, ",\"superd\":");
    const struct cs_superd_counters *c = counters_view.p;
    if (c && counters_view.len >= sizeof *c)
        put(o, "{\"pings\":%llu,\"restarts\":%llu}",
            (unsigned long long)__atomic_load_n(&c->pings, __ATOMIC_ACQUIRE),
            (unsigned long long)__atomic_load_n(&c->restarts, __ATOMIC_ACQUIRE));
    else
        put(o, "null");
    put(o, ",\"ring\":");
    const struct cs_stats_header *r = ring();
    if (r)
        put(o, "{\"write_count\":%llu}", (unsigned long long)stats_ring_count(r));
    else
        put(o, "null");
    put(o, ",\"autofocus\":%s}", last_af[0] ? last_af : "null");
}

static const char *method_name(int m)
{
    const char *s = sweep_method_name(m);
    return s ? s : "unknown";
}

// Writes one ring record (number n) as a JSON object.
static void put_record(struct out *o, const struct cs_stats_entry *e, uint64_t n)
{
    if (e->kind == CS_STATS_KIND_FRAME) {
        put(o, "{\"n\":%llu,\"kind\":\"frame\",\"sweep\":%lld,\"method\":\"%s\",\"frame\":%lld,"
            "\"t_frame_ns\":%lld,\"z_um\":", (unsigned long long)n, (long long)e->sweep_id,
            method_name(e->method), (long long)e->frame_no, (long long)e->t_frame_ns);
        put_num(o, e->z_est_um);
        put(o, ",\"score\":");
        put_num(o, e->score);
        put(o, "}");
    } else if (e->kind == CS_STATS_KIND_SWEEP_END) {
        const char *st = sweep_af_status_name(e->status);
        put(o, "{\"n\":%llu,\"kind\":\"sweep_end\",\"sweep\":%lld,\"method\":\"%s\","
            "\"status\":\"%s\",\"peak_z_um\":", (unsigned long long)n, (long long)e->sweep_id,
            method_name(e->method), st ? st : "unknown");
        put_num(o, e->peak_z_um);
        put(o, ",\"t_taken_ms\":%.3f,\"frames_used\":%d,\"frames_missed\":%d}",
            (double)e->t_taken_ns / 1e6, e->frames_used, e->frames_missed);
    } else {
        put(o, "{\"n\":%llu,\"kind\":\"unknown\"}", (unsigned long long)n);
    }
}

// ---- connections

enum cstate {
    C_FREE = 0,
    // Reading the request
    C_READ,
    // Sending a reply, then closing
    C_WRITE,
    // Waiting for the autofocus helper's answer
    C_AF,
    // A Server-Sent Events stream
    C_SSE
};

struct client {
    enum cstate state;
    int     fd;
    int64_t t_open;
    // When the reply started (C_WRITE), or when the stream last sent anything (C_SSE)
    int64_t t_mark;
    char    in[HTTP_HEAD_MAX + HTTP_BODY_MAX];
    size_t  in_n;
    char    out[OUT_MAX];
    size_t  out_off, out_n;
    // The stream's place in the ring, and records it could not take
    struct stats_reader rd;
    uint64_t missed, missed_told, sent;
    // For the log line
    const char *what;
    int     status;
};

static struct client clients[MAX_CLIENTS];
static int listen_fd = -1;

// The autofocus in flight: its helper process, the pipe it answers on, the client waiting
static pid_t af_pid = -1;
static int af_fd = -1;
static struct client *af_client;
static int64_t af_t_sent;

static const char *route_name(enum http_route r)
{
    switch (r) {
    case HTTP_ROUTE_INDEX:     return "GET /";
    case HTTP_ROUTE_STATUS:    return "GET /status";
    case HTTP_ROUTE_STREAM:    return "GET /stream";
    case HTTP_ROUTE_AUTOFOCUS: return "POST /autofocus";
    }
    return "?";
}

static void close_client(struct client *c)
{
    if (c->state == C_FREE)
        return;
    if (c == af_client)
        // The answer will still be kept as the last result
        af_client = NULL;
    close(c->fd);
    c->state = C_FREE;
}

// Takes a status, a content type and a body; queues the whole reply and logs the request.
static void reply(struct client *c, int status, const char *type, const char *body, size_t len)
{
    int h = snprintf(c->out, sizeof c->out, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\n"
                     "Content-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                     status, http_reason(status), type, len);
    if (h < 0 || (size_t)h + len > sizeof c->out) {
        status = 500;
        h = snprintf(c->out, sizeof c->out, "HTTP/1.1 500 %s\r\nContent-Length: 0\r\n"
                     "Connection: close\r\n\r\n", http_reason(500));
        len = 0;
    }
    memcpy(c->out + h, body, len);
    c->out_off = 0;
    c->out_n = (size_t)h + len;
    c->state = C_WRITE;
    c->t_mark = now_ns();
    c->status = status;
    say("%s -> %d (%zu bytes, %.1f ms)", c->what ? c->what : "request", status, len,
        (double)(now_ns() - c->t_open) / 1e6);
}

// A JSON error body {"error": msg}; msg holds no quote or backslash.
static void reply_error(struct client *c, int status, const char *msg)
{
    char body[256];
    int n = snprintf(body, sizeof body, "{\"error\":\"%s\"}", msg);
    reply(c, status, "application/json", body, (size_t)(n < (int)sizeof body ? n : 0));
}

// ---- POST /autofocus: a helper process sends AUTOFOCUS, so this thread never waits on focusd

enum af_kind { AF_REPLY = 1, AF_NOT_RUNNING, AF_TIMEOUT, AF_FAILED };

struct af_result {
    int32_t kind;
    int32_t err;
    struct cs_af_reply r;
};

// The helper's whole life: takes the request, sends it to focusd with a deadline and writes what
// happened to fd; never returns.
static void af_helper(int fd, const struct http_af *af)
{
    struct af_result res;
    memset(&res, 0, sizeof res);
    // name_open() finds focusd by the name it registered with name_attach().
    int coid = name_open(CS_FOCUSD_NAME, 0);
    if (coid == -1) {
        res.kind = AF_NOT_RUNNING;
        res.err = errno;
    } else {
        struct cs_af_request q;
        memset(&q, 0, sizeof q);
        q.type = CS_FOCUSD_MSG_AUTOFOCUS;
        q.method = af->method;
        q.z_centre_um = af->centre_um;
        q.z_range_um = af->range_um;
        uint64_t ns = (uint64_t)AF_DEADLINE_NS;
        // TimerTimeout() bounds the next kernel call, the MsgSend(), while it waits to be
        // received and for the reply; focusd's channel lets it unblock at once.
        if (TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns,
                         NULL) == -1) {
            res.kind = AF_FAILED;
            res.err = errno;
        } else if (MsgSend(coid, &q, sizeof q, &res.r, sizeof res.r) == -1) {
            res.err = errno;
            res.kind = errno == ETIMEDOUT ? AF_TIMEOUT
                     : (errno == ESRCH || errno == EBADF) ? AF_NOT_RUNNING : AF_FAILED;
        } else {
            res.kind = AF_REPLY;
        }
    }
    // Smaller than PIPE_BUF, so the parent reads it whole.
    ssize_t w = write(fd, &res, sizeof res);
    _exit(w == (ssize_t)sizeof res ? 0 : 1);
}

static void start_autofocus(struct client *c, const char *body, size_t len)
{
    struct http_af af;
    char err[128];
    if (http_parse_af(body, len, &af, err, sizeof err) != 0) {
        reply_error(c, 400, err);
        return;
    }
    if (af_pid != -1) {
        // One at a time from here; focusd itself refuses a second one BUSY too.
        reply(c, 409, "application/json", "{\"status\":\"busy\",\"from\":\"httpd\"}", 33);
        return;
    }
    int p[2];
    if (pipe(p) == -1) {
        reply_error(c, 500, "pipe failed");
        return;
    }
    fflush(stdout);
    pid_t pid = fork();
    if (pid == -1) {
        close(p[0]);
        close(p[1]);
        reply_error(c, 500, "fork failed");
        return;
    }
    if (pid == 0) {
        // The helper keeps only its pipe end; the sockets stay with the parent.
        close(p[0]);
        if (listen_fd != -1)
            close(listen_fd);
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (clients[i].state != C_FREE)
                close(clients[i].fd);
        af_helper(p[1], &af);
    }
    close(p[1]);
    af_pid = pid;
    af_fd = p[0];
    af_client = c;
    af_t_sent = now_ns();
    c->state = C_AF;
}

// Turns the helper's answer (NULL if it gave none) into last_af and the waiting client's reply.
static void finish_autofocus(const struct af_result *res)
{
    char body[512];
    struct out o = { body, sizeof body, 0, 0 };
    int status;
    if (!res) {
        status = 504;
        put(&o, "{\"error\":\"no answer from the autofocus helper in time\"}");
    } else if (res->kind == AF_NOT_RUNNING) {
        status = 503;
        put(&o, "{\"error\":\"focusd is not running\"}");
    } else if (res->kind == AF_TIMEOUT) {
        status = 504;
        put(&o, "{\"error\":\"focusd did not reply before the deadline\"}");
    } else if (res->kind != AF_REPLY) {
        status = 500;
        put(&o, "{\"error\":\"sending to focusd failed: %s\"}", strerror(res->err));
    } else {
        const struct cs_af_reply *r = &res->r;
        status = r->status == CS_AF_BUSY ? 409 : 200;
        const char *st = sweep_af_status_name(r->status);
        put(&o, "{\"status\":\"%s\",\"sweep_id\":%lld,\"peak_z_um\":", st ? st : "unknown",
            (long long)r->sweep_id);
        put_num(&o, r->status == CS_AF_OK ? r->peak_z_um : NAN);
        put(&o, ",\"t_taken_ms\":%.3f,\"frames_used\":%d,\"frames_missed\":%d,\"err\":",
            (double)r->t_taken_ns / 1e6, r->frames_used, r->frames_missed);
        if (r->status == CS_AF_ERROR)
            put(&o, "\"%s\"}", strerror(r->err));
        else
            put(&o, "null}");
    }
    if (o.full) {
        status = 500;
        snprintf(body, sizeof body, "{\"error\":\"reply too long\"}");
        o.n = strlen(body);
    }
    snprintf(last_af, sizeof last_af, "{\"http\":%d,\"reply\":%.*s}", status, (int)o.n, body);
    if (af_client)
        reply(af_client, status, "application/json", body, o.n);
    else
        say("POST /autofocus -> %d after the browser had gone", status);
    close(af_fd);
    af_fd = -1;
    af_pid = -1;
    af_client = NULL;
}

// ---- requests and streams

static void start_stream(struct client *c)
{
    static const char head[] = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                               "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    memcpy(c->out, head, sizeof head - 1);
    c->out_off = 0;
    c->out_n = sizeof head - 1;
    c->state = C_SSE;
    c->t_mark = now_ns();
    c->missed = c->missed_told = c->sent = 0;
    const struct cs_stats_header *r = ring();
    if (r)
        stats_reader_newest(&c->rd, r);
    else
        c->rd.next = 1;
    c->status = 200;
    say("GET /stream -> 200 (stream opened)");
}

static void handle_request(struct client *c, const struct http_request *rq)
{
    c->what = route_name(rq->route);
    switch (rq->route) {
    case HTTP_ROUTE_INDEX:
        reply(c, 200, "text/html; charset=utf-8", page, page_len);
        break;
    case HTTP_ROUTE_STATUS: {
        static char body[OUT_MAX - 512];
        struct out o = { body, sizeof body, 0, 0 };
        put_status(&o);
        if (o.full)
            reply_error(c, 500, "status too long");
        else
            reply(c, 200, "application/json", body, o.n);
        break;
    }
    case HTTP_ROUTE_STREAM:
        start_stream(c);
        break;
    case HTTP_ROUTE_AUTOFOCUS:
        start_autofocus(c, c->in + rq->head_len, rq->body_len);
        break;
    }
}

static void on_readable(struct client *c)
{
    if (c->state == C_SSE || c->state == C_WRITE || c->state == C_AF) {
        // Nothing more is read; a zero read or an error means the browser has gone.
        char sink[256];
        ssize_t r = recv(c->fd, sink, sizeof sink, 0);
        if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
            if (c->state == C_SSE)
                say("GET /stream closed: %llu records sent, %llu missed",
                    (unsigned long long)c->sent, (unsigned long long)c->missed);
            close_client(c);
        }
        return;
    }
    ssize_t r = recv(c->fd, c->in + c->in_n, sizeof c->in - c->in_n, 0);
    if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
        close_client(c);
        return;
    }
    if (r < 0)
        return;
    c->in_n += (size_t)r;
    struct http_request rq;
    int st = http_parse(c->in, c->in_n, &rq);
    if (st == HTTP_NEED_MORE && c->in_n == sizeof c->in)
        // Cannot happen: the head and body limits add up to the buffer
        st = 413;
    if (st == HTTP_READY)
        handle_request(c, &rq);
    else if (st != HTTP_NEED_MORE)
        reply_error(c, st, http_reason(st));
}

static void on_writable(struct client *c)
{
    while (c->out_off < c->out_n) {
        ssize_t w = send(c->fd, c->out + c->out_off, c->out_n - c->out_off, 0);
        if (w < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return;
            close_client(c);
            return;
        }
        c->out_off += (size_t)w;
        c->t_mark = now_ns();
    }
    c->out_off = c->out_n = 0;
    if (c->state == C_WRITE)
        close_client(c);
}

// Takes an event's text; queues it on the stream if it fits whole. Returns 1 if queued.
static int sse_queue(struct client *c, const char *text, size_t len)
{
    if (c->out_off > 0) {
        memmove(c->out, c->out + c->out_off, c->out_n - c->out_off);
        c->out_n -= c->out_off;
        c->out_off = 0;
    }
    if (c->out_n + len > sizeof c->out)
        return 0;
    memcpy(c->out + c->out_n, text, len);
    c->out_n += len;
    return 1;
}

// Every tick: each stream takes the ring's new records; those that do not fit are missed.
static void stream_records(void)
{
    const struct cs_stats_header *r = ring();
    if (!r)
        return;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        struct client *c = &clients[i];
        if (c->state != C_SSE)
            continue;
        struct cs_stats_entry e;
        char ev[512];
        while (stats_reader_next(&c->rd, r, &e, &c->missed) == STATS_READ_GOT) {
            struct out o = { ev, sizeof ev, 0, 0 };
            put(&o, "data: ");
            put_record(&o, &e, c->rd.next - 1);
            put(&o, "\n\n");
            if (!o.full && sse_queue(c, ev, o.n))
                c->sent++;
            else
                c->missed++;
        }
    }
}

// Every second: each stream gets a status event, and a missed event if records were lost.
static void stream_status(void)
{
    static char ev[OUT_MAX / 2];
    struct out o = { ev, sizeof ev, 0, 0 };
    put(&o, "event: status\ndata: ");
    put_status(&o);
    put(&o, "\n\n");
    for (int i = 0; i < MAX_CLIENTS; i++) {
        struct client *c = &clients[i];
        if (c->state != C_SSE)
            continue;
        if (c->missed != c->missed_told) {
            char m[96];
            int n = snprintf(m, sizeof m, "event: missed\ndata: {\"records\":%llu}\n\n",
                             (unsigned long long)c->missed);
            if (sse_queue(c, m, (size_t)n))
                c->missed_told = c->missed;
        }
        if (!o.full)
            sse_queue(c, ev, o.n);
    }
}

static void accept_clients(void)
{
    for (;;) {
        int fd = accept(listen_fd, NULL, NULL);
        if (fd == -1)
            return;
        int fl = fcntl(fd, F_GETFL);
        if (fl == -1 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) == -1) {
            close(fd);
            continue;
        }
        struct client *c = NULL;
        for (int i = 0; i < MAX_CLIENTS && !c; i++)
            if (clients[i].state == C_FREE)
                c = &clients[i];
        if (!c) {
            static const char full[] = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\n"
                                       "Connection: close\r\n\r\n";
            // Best effort: a fresh socket's buffer takes this at once, or it is dropped.
            ssize_t w = send(fd, full, sizeof full - 1, 0);
            (void)w;
            close(fd);
            say("connection refused -> 503 (%d clients already)", MAX_CLIENTS);
            continue;
        }
        memset(c, 0, offsetof(struct client, in));
        c->in_n = c->out_n = c->out_off = 0;
        c->state = C_READ;
        c->fd = fd;
        c->t_open = now_ns();
        c->what = NULL;
    }
}

// Closes connections past their time: a request not whole after 5 s gets 408.
static void check_timeouts(int64_t now)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        struct client *c = &clients[i];
        if (c->state == C_READ && now - c->t_open > READ_TIMEOUT_NS) {
            c->what = "request";
            reply_error(c, 408, "the request did not arrive whole within 5 s");
        } else if (c->state == C_WRITE && now - c->t_mark > WRITE_TIMEOUT_NS) {
            say("%s: the browser took nothing for 10 s; dropped", c->what ? c->what : "reply");
            close_client(c);
        } else if (c->state == C_SSE && c->out_n > c->out_off && now - c->t_mark > STALL_NS) {
            say("GET /stream: the browser took nothing for 10 s; closed (%llu records sent, "
                "%llu missed)", (unsigned long long)c->sent, (unsigned long long)c->missed);
            close_client(c);
        }
    }
    if (af_pid != -1 && now - af_t_sent > AF_DEADLINE_NS + AF_GRACE_NS) {
        kill(af_pid, SIGKILL);
        finish_autofocus(NULL);
    }
}

// ---- start-up

// Reads dir/index.html (a fixed name, nothing from any request) into page. Returns -1 on error.
static int load_page(const char *dir)
{
    char path[1024];
    if (snprintf(path, sizeof path, "%s/index.html", dir) >= (int)sizeof path) {
        fprintf(stderr, "httpd: dashboard folder name too long\n");
        return -1;
    }
    long n = read_small(path, page, sizeof page);
    if (n < 0) {
        fprintf(stderr, "httpd: cannot read the dashboard page: %s\n", strerror(errno));
        return -1;
    }
    if ((size_t)n >= sizeof page - 1) {
        fprintf(stderr, "httpd: the dashboard page is over %d bytes\n", PAGE_MAX - 1);
        return -1;
    }
    page_len = (size_t)n;
    return 0;
}

static int usage(void)
{
    fprintf(stderr, "usage: httpd -d <dashboard folder> [-P <progress file>] [-L <scand log "
            "folder>] [-p <counters name>] [-R <stats ring name>] [-l <port>]\n");
    return 2;
}

int main(int argc, char **argv)
{
    const char *dash = NULL, *logdir = NULL;
    long port = DEFAULT_PORT;
    int opt;
    while ((opt = getopt(argc, argv, "d:P:L:p:R:l:")) != -1) {
        switch (opt) {
        case 'd': dash = optarg; break;
        case 'P': progress_path = optarg; break;
        case 'L': logdir = optarg; break;
        case 'p': counters_view.name = optarg; break;
        case 'R': ring_view.name = optarg; break;
        case 'l': {
            char *end;
            port = strtol(optarg, &end, 10);
            if (*end || port < 1 || port > 65535)
                return usage();
            break;
        }
        default: return usage();
        }
    }
    if (!dash || optind != argc)
        return usage();
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (load_page(dash) != 0)
        return 1;
    if (logdir && snprintf(tile_csv, sizeof tile_csv, "%s/scand-tile.csv", logdir) >=
                      (int)sizeof tile_csv) {
        fprintf(stderr, "httpd: log folder name too long\n");
        return 1;
    }

    // SIGTERM and SIGINT stay pending and are picked up each tick by sigtimedwait(), so no signal
    // handler runs; SIGPIPE is ignored so a closed browser shows as a send() error.
    sigset_t stop;
    sigemptyset(&stop);
    sigaddset(&stop, SIGTERM);
    sigaddset(&stop, SIGINT);
    if (sigprocmask(SIG_BLOCK, &stop, NULL) != 0) {
        fprintf(stderr, "httpd: sigprocmask failed\n");
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    // The autofocus helpers are reaped by the system, never waited for.
    signal(SIGCHLD, SIG_IGN);

    // ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET) pins this, the only thread, to core 0 like the loop
    // processes, where its low priority means it runs only when they do not need the core.
    unsigned mask = 0x1;
    if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &mask) == -1) {
        fprintf(stderr, "httpd: ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, core 0): %s\n",
                strerror(errno));
        return 1;
    }
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = HTTPD_PRIO;
    // SCHED_FIFO at 15: below every loop process, so it can never take their time.
    if (sched_setscheduler(0, SCHED_FIFO, &sp) == -1) {
        fprintf(stderr, "httpd: sched_setscheduler(SCHED_FIFO, %d): %s\n", HTTPD_PRIO,
                strerror(errno));
        return 1;
    }

    listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    int fl;
    if (listen_fd == -1 ||
        setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) == -1 ||
        bind(listen_fd, (struct sockaddr *)&addr, sizeof addr) == -1 ||
        listen(listen_fd, 8) == -1 || (fl = fcntl(listen_fd, F_GETFL)) == -1 ||
        fcntl(listen_fd, F_SETFL, fl | O_NONBLOCK) == -1) {
        fprintf(stderr, "httpd: cannot listen on port %ld: %s\n", port, strerror(errno));
        return 1;
    }
    view_refresh(&ring_view, sizeof(struct cs_stats_header));
    view_refresh(&counters_view, sizeof(struct cs_superd_counters));
    say("ready: pid %d, priority %d, pinned to core 0, port %ld; page %zu bytes; stats ring %s; "
        "counters %s; at most %d clients", (int)getpid(), HTTPD_PRIO, port, page_len,
        ring() ? "found" : "not there yet", counters_view.p ? "found" : "not there yet",
        MAX_CLIENTS);

    int64_t next_tick = now_ns() + TICK_NS, next_status = now_ns() + STATUS_EVERY_NS;
    for (;;) {
        struct pollfd pfd[MAX_CLIENTS + 2];
        struct client *who[MAX_CLIENTS + 2];
        int n = 0;
        pfd[n].fd = listen_fd;
        pfd[n].events = POLLIN;
        who[n++] = NULL;
        int af_slot = -1;
        if (af_fd != -1) {
            af_slot = n;
            pfd[n].fd = af_fd;
            pfd[n].events = POLLIN;
            who[n++] = NULL;
        }
        for (int i = 0; i < MAX_CLIENTS; i++) {
            struct client *c = &clients[i];
            if (c->state == C_FREE)
                continue;
            pfd[n].fd = c->fd;
            pfd[n].events = POLLIN | (c->out_n > c->out_off ? POLLOUT : 0);
            who[n++] = c;
        }
        int64_t now = now_ns();
        int wait_ms = next_tick > now ? (int)((next_tick - now + MS - 1) / MS) : 0;
        int rc = poll(pfd, (nfds_t)n, wait_ms);
        if (rc < 0 && errno != EINTR) {
            fprintf(stderr, "httpd: poll: %s\n", strerror(errno));
            return 1;
        }
        for (int k = 0; rc > 0 && k < n; k++) {
            if (!pfd[k].revents)
                continue;
            if (k == 0) {
                accept_clients();
            } else if (k == af_slot) {
                struct af_result res;
                ssize_t r = read(af_fd, &res, sizeof res);
                finish_autofocus(r == (ssize_t)sizeof res ? &res : NULL);
            } else if (who[k]->state != C_FREE) {
                if (pfd[k].revents & (POLLIN | POLLHUP | POLLERR))
                    on_readable(who[k]);
                if (who[k]->state != C_FREE && (pfd[k].revents & POLLOUT))
                    on_writable(who[k]);
            }
        }
        now = now_ns();
        if (now >= next_tick) {
            next_tick = now + TICK_NS;
            stream_records();
            check_timeouts(now);
            struct timespec zero = { 0, 0 };
            int sig = sigtimedwait(&stop, NULL, &zero);
            if (sig == SIGTERM || sig == SIGINT) {
                say("stopping on signal %d", sig);
                break;
            }
        }
        if (now >= next_status) {
            next_status = now + STATUS_EVERY_NS;
            // A restarted focusd or superd makes a new object under the same name.
            if (view_refresh(&ring_view, sizeof(struct cs_stats_header))) {
                const struct cs_stats_header *r = ring();
                for (int i = 0; i < MAX_CLIENTS; i++)
                    if (clients[i].state == C_SSE) {
                        if (r)
                            stats_reader_newest(&clients[i].rd, r);
                        else
                            clients[i].rd.next = 1;
                    }
                say("stats ring %s", r ? "mapped (focusd started)" : "gone (focusd stopped)");
            }
            view_refresh(&counters_view, sizeof(struct cs_superd_counters));
            stream_status();
        }
    }
    for (int i = 0; i < MAX_CLIENTS; i++)
        close_client(&clients[i]);
    if (af_pid != -1)
        kill(af_pid, SIGKILL);
    close(listen_fd);
    say("stopped");
    return 0;
}
