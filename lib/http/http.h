// httpd's request parsing: the request line and headers, the routes, the autofocus JSON body.

#ifndef CLEARSWEEP_HTTP_H
#define CLEARSWEEP_HTTP_H

#include <stddef.h>

// Request line and headers, with their closing blank line, in bytes
#define HTTP_HEAD_MAX 8192
// A request body, in bytes
#define HTTP_BODY_MAX 1024

// The only things httpd serves; any other path is 404, whatever the method.
enum http_route {
    // GET / or GET /index.html: the dashboard page
    HTTP_ROUTE_INDEX = 0,
    // GET /status
    HTTP_ROUTE_STATUS,
    // GET /stream: Server-Sent Events
    HTTP_ROUTE_STREAM,
    // POST /autofocus
    HTTP_ROUTE_AUTOFOCUS
};

struct http_request {
    enum http_route route;
    // Bytes of the request line and headers, with the blank line
    size_t head_len;
    // Content-Length; 0 if none
    size_t body_len;
};

// http_parse() returns 0 if more bytes are needed, else an HTTP status.
#define HTTP_NEED_MORE 0
#define HTTP_READY     200

// Takes the bytes received so far on a connection; once the head and the whole body are there,
// fills *r and returns HTTP_READY. Errors: the HTTP status to send (400 malformed, 404 unknown
// path, 405 method not allowed, 411 POST with no length, 413 head or body too large).
int http_parse(const char *buf, size_t len, struct http_request *r);

// Returns the status line's reason phrase for an HTTP status, "Error" for one not used here.
const char *http_reason(int status);

// The autofocus body, checked.
struct http_af {
    // A CS_METHOD_ code
    int    method;
    double centre_um;
    double range_um;
};

// ASSUMPTION: an autofocus centre within 1000 µm of 0, beyond every stack in the dataset.
#define HTTP_AF_CENTRE_MAX_UM 1000.0
// ASSUMPTION: an autofocus range of at most 100 µm, as long as any stack doubled.
#define HTTP_AF_RANGE_MAX_UM  100.0

// Takes the body {"method": "<name>", "centre_um": <number>, "range_um": <number>} and fills *af.
// Returns 0, or 400 with err saying what is wrong (bad JSON, unknown or missing key, out of range).
int http_parse_af(const char *body, size_t len, struct http_af *af, char *err, size_t err_len);

#endif
