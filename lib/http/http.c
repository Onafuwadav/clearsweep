// httpd's request parsing: every read is bounded by the length given, never by a NUL.

#include "http.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../sweep/sweep.h"

// Returns the offset just past the first "\r\n\r\n" in buf[0..len), or 0 if there is none.
static size_t head_end(const char *buf, size_t len)
{
    for (size_t i = 0; i + 4 <= len; i++)
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n')
            return i + 4;
    return 0;
}

static int is_upper(char c) { return c >= 'A' && c <= 'Z'; }
static int is_digit(char c) { return c >= '0' && c <= '9'; }

static int lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

// Takes a header name of n bytes; returns 1 if it equals want (lower case), ignoring case.
static int name_is(const char *name, size_t n, const char *want)
{
    if (strlen(want) != n)
        return 0;
    for (size_t i = 0; i < n; i++)
        if (lower(name[i]) != want[i])
            return 0;
    return 1;
}

static int same(const char *s, size_t n, const char *want)
{
    return strlen(want) == n && memcmp(s, want, n) == 0;
}

// Takes the path (before any '?') and the method; returns the route, or -404 / -405.
static int route_of(const char *path, size_t plen, const char *meth, size_t mlen)
{
    // No route has "..", so this only says it plainly: such a path is never mapped to a file.
    for (size_t i = 0; i + 1 < plen; i++)
        if (path[i] == '.' && path[i + 1] == '.')
            return -404;
    int get = same(meth, mlen, "GET"), post = same(meth, mlen, "POST");
    if (same(path, plen, "/") || same(path, plen, "/index.html"))
        return get ? HTTP_ROUTE_INDEX : -405;
    if (same(path, plen, "/status"))
        return get ? HTTP_ROUTE_STATUS : -405;
    if (same(path, plen, "/stream"))
        return get ? HTTP_ROUTE_STREAM : -405;
    if (same(path, plen, "/autofocus"))
        return post ? HTTP_ROUTE_AUTOFOCUS : -405;
    return -404;
}

int http_parse(const char *buf, size_t len, struct http_request *r)
{
    size_t scan = len < HTTP_HEAD_MAX ? len : HTTP_HEAD_MAX;
    size_t hl = head_end(buf, scan);
    if (hl == 0)
        return len >= HTTP_HEAD_MAX ? 413 : HTTP_NEED_MORE;

    // Request line: METHOD SP target SP HTTP/1.x CRLF
    size_t i = 0, line_end = 0;
    while (buf[line_end] != '\r')
        line_end++;
    size_t m0 = i;
    while (i < line_end && is_upper(buf[i]))
        i++;
    size_t mlen = i - m0;
    if (mlen == 0 || mlen > 16 || i >= line_end || buf[i] != ' ')
        return 400;
    size_t t0 = ++i;
    while (i < line_end && buf[i] != ' ') {
        // Printable ASCII only in the target
        if ((unsigned char)buf[i] <= 0x20 || (unsigned char)buf[i] >= 0x7F)
            return 400;
        i++;
    }
    size_t tlen = i - t0;
    if (tlen == 0 || buf[t0] != '/' || i >= line_end)
        return 400;
    i++;
    if (!same(buf + i, line_end - i, "HTTP/1.1") && !same(buf + i, line_end - i, "HTTP/1.0"))
        return 400;
    size_t plen = 0;
    while (plen < tlen && buf[t0 + plen] != '?')
        plen++;
    int route = route_of(buf + t0, plen, buf + m0, mlen);
    if (route < 0)
        return -route;

    // Headers: "Name: value" lines up to the blank line.
    int have_len = 0;
    size_t body = 0;
    size_t p = line_end + 2;
    while (p < hl - 2) {
        size_t e = p;
        while (buf[e] != '\r')
            e++;
        if (buf[e + 1] != '\n')
            return 400;
        size_t colon = p;
        while (colon < e && buf[colon] != ':')
            colon++;
        if (colon == p || colon == e)
            return 400;
        for (size_t k = p; k < colon; k++)
            if ((unsigned char)buf[k] <= 0x20 || (unsigned char)buf[k] >= 0x7F)
                return 400;
        size_t v = colon + 1;
        while (v < e && (buf[v] == ' ' || buf[v] == '\t'))
            v++;
        size_t ve = e;
        while (ve > v && (buf[ve - 1] == ' ' || buf[ve - 1] == '\t'))
            ve--;
        if (name_is(buf + p, colon - p, "content-length")) {
            if (have_len || ve == v)
                return 400;
            have_len = 1;
            body = 0;
            for (size_t k = v; k < ve; k++) {
                if (!is_digit(buf[k]))
                    return 400;
                // Stop counting once past the limit, so no overflow
                if (body <= HTTP_BODY_MAX)
                    body = body * 10 + (size_t)(buf[k] - '0');
            }
            if (body > HTTP_BODY_MAX)
                return 413;
        } else if (name_is(buf + p, colon - p, "transfer-encoding")) {
            // Chunked bodies are not taken: a body must give its length.
            return 400;
        }
        p = e + 2;
    }
    if (route == HTTP_ROUTE_AUTOFOCUS && !have_len)
        return 411;
    if (route != HTTP_ROUTE_AUTOFOCUS && body > 0)
        return 400;
    if (len < hl + body)
        return HTTP_NEED_MORE;
    r->route = (enum http_route)route;
    r->head_len = hl;
    r->body_len = body;
    return HTTP_READY;
}

const char *http_reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default:  return "Error";
    }
}

// ---- the autofocus body: a flat JSON object of strings and numbers, nothing nested

struct cursor {
    const char *s;
    size_t n, i;
};

static void skip_ws(struct cursor *c)
{
    while (c->i < c->n && (c->s[c->i] == ' ' || c->s[c->i] == '\t' || c->s[c->i] == '\r' ||
                           c->s[c->i] == '\n'))
        c->i++;
}

// Reads a JSON string with no escapes into out (len bytes with its NUL); returns 0, or -1.
static int read_string(struct cursor *c, char *out, size_t len)
{
    if (c->i >= c->n || c->s[c->i] != '"')
        return -1;
    c->i++;
    size_t k = 0;
    while (c->i < c->n && c->s[c->i] != '"') {
        unsigned char ch = (unsigned char)c->s[c->i];
        if (ch < 0x20 || ch == '\\' || ch >= 0x7F || k + 1 >= len)
            return -1;
        out[k++] = (char)ch;
        c->i++;
    }
    if (c->i >= c->n)
        return -1;
    c->i++;
    out[k] = '\0';
    return 0;
}

// Reads a JSON number (-?digits[.digits][(e|E)[+-]digits]) into *v; returns 0, or -1.
static int read_number(struct cursor *c, double *v)
{
    size_t start = c->i, i = c->i;
    if (i < c->n && c->s[i] == '-')
        i++;
    size_t d = i;
    while (i < c->n && is_digit(c->s[i]))
        i++;
    if (i == d)
        return -1;
    if (i < c->n && c->s[i] == '.') {
        size_t f = ++i;
        while (i < c->n && is_digit(c->s[i]))
            i++;
        if (i == f)
            return -1;
    }
    if (i < c->n && (c->s[i] == 'e' || c->s[i] == 'E')) {
        i++;
        if (i < c->n && (c->s[i] == '+' || c->s[i] == '-'))
            i++;
        size_t x = i;
        while (i < c->n && is_digit(c->s[i]))
            i++;
        if (i == x)
            return -1;
    }
    char tmp[64];
    if (i - start >= sizeof tmp)
        return -1;
    memcpy(tmp, c->s + start, i - start);
    tmp[i - start] = '\0';
    *v = strtod(tmp, NULL);
    c->i = i;
    return 0;
}

static int bad(char *err, size_t err_len, const char *what)
{
    snprintf(err, err_len, "%s", what);
    return 400;
}

int http_parse_af(const char *body, size_t len, struct http_af *af, char *err, size_t err_len)
{
    struct cursor c = { body, len, 0 };
    char method[32] = "";
    int have_m = 0, have_c = 0, have_r = 0;
    double centre = 0, range = 0;
    skip_ws(&c);
    if (c.i >= c.n || c.s[c.i] != '{')
        return bad(err, err_len, "the body is not a JSON object");
    c.i++;
    skip_ws(&c);
    if (c.i < c.n && c.s[c.i] == '}')
        return bad(err, err_len, "method, centre_um and range_um are all needed");
    for (;;) {
        char key[32];
        skip_ws(&c);
        if (read_string(&c, key, sizeof key) != 0)
            return bad(err, err_len, "bad JSON: a key is not a plain string");
        skip_ws(&c);
        if (c.i >= c.n || c.s[c.i] != ':')
            return bad(err, err_len, "bad JSON: no ':' after a key");
        c.i++;
        skip_ws(&c);
        if (strcmp(key, "method") == 0) {
            if (have_m)
                return bad(err, err_len, "method given twice");
            if (read_string(&c, method, sizeof method) != 0)
                return bad(err, err_len, "method must be a short plain string");
            have_m = 1;
        } else if (strcmp(key, "centre_um") == 0 || strcmp(key, "range_um") == 0) {
            int is_c = key[0] == 'c';
            if (is_c ? have_c : have_r)
                return bad(err, err_len, is_c ? "centre_um given twice" : "range_um given twice");
            double v;
            if (read_number(&c, &v) != 0)
                return bad(err, err_len, is_c ? "centre_um must be a JSON number"
                                              : "range_um must be a JSON number");
            if (is_c) { centre = v; have_c = 1; } else { range = v; have_r = 1; }
        } else {
            return bad(err, err_len, "unknown key: only method, centre_um and range_um");
        }
        skip_ws(&c);
        if (c.i < c.n && c.s[c.i] == ',') {
            c.i++;
            continue;
        }
        if (c.i < c.n && c.s[c.i] == '}') {
            c.i++;
            break;
        }
        return bad(err, err_len, "bad JSON: expected ',' or '}'");
    }
    skip_ws(&c);
    if (c.i != c.n)
        return bad(err, err_len, "bad JSON: text after the object");
    if (!have_m || !have_c || !have_r)
        return bad(err, err_len, "method, centre_um and range_um are all needed");
    int m = sweep_method_from_name(method);
    if (m == 0)
        return bad(err, err_len, "method must be clearsweep, flowb, flowb_ramps or stopgo");
    if (!isfinite(centre) || fabs(centre) > HTTP_AF_CENTRE_MAX_UM) {
        snprintf(err, err_len, "centre_um must be within %g um of 0", HTTP_AF_CENTRE_MAX_UM);
        return 400;
    }
    if (!isfinite(range) || !(range > 0) || range > HTTP_AF_RANGE_MAX_UM) {
        snprintf(err, err_len, "range_um must be above 0 and at most %g um", HTTP_AF_RANGE_MAX_UM);
        return 400;
    }
    af->method = m;
    af->centre_um = centre;
    af->range_um = range;
    return 0;
}
