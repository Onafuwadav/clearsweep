// Host tests: lib/http's request parser and autofocus body: routes, limits and refusals.

#include "test.h"
#include "../lib/http/http.h"
#include "clearsweep.h"

#include <math.h>
#include <string.h>

static char big[3 * HTTP_HEAD_MAX];

static int parse(const char *text, struct http_request *r)
{
    return http_parse(text, strlen(text), r);
}

static void test_routes(void)
{
    struct http_request r;
    CHECK(parse("GET / HTTP/1.1\r\nHost: x\r\n\r\n", &r) == HTTP_READY);
    CHECK(r.route == HTTP_ROUTE_INDEX && r.body_len == 0);
    CHECK(r.head_len == strlen("GET / HTTP/1.1\r\nHost: x\r\n\r\n"));
    CHECK(parse("GET /index.html HTTP/1.0\r\n\r\n", &r) == HTTP_READY &&
          r.route == HTTP_ROUTE_INDEX);
    CHECK(parse("GET /status HTTP/1.1\r\n\r\n", &r) == HTTP_READY && r.route == HTTP_ROUTE_STATUS);
    // A query string is ignored for routing
    CHECK(parse("GET /status?t=1 HTTP/1.1\r\n\r\n", &r) == HTTP_READY &&
          r.route == HTTP_ROUTE_STATUS);
    CHECK(parse("GET /stream HTTP/1.1\r\nAccept: text/event-stream\r\n\r\n", &r) == HTTP_READY &&
          r.route == HTTP_ROUTE_STREAM);
    const char *post = "POST /autofocus HTTP/1.1\r\ncontent-LENGTH: 5\r\n\r\n{...}";
    CHECK(parse(post, &r) == HTTP_READY && r.route == HTTP_ROUTE_AUTOFOCUS && r.body_len == 5);
    // Pipelined bytes after the body do not matter
    CHECK(parse("GET /status HTTP/1.1\r\n\r\nGET / HTTP/1.1\r\n", &r) == HTTP_READY);
}

static void test_need_more(void)
{
    struct http_request r;
    CHECK(parse("", &r) == HTTP_NEED_MORE);
    CHECK(parse("GET / HTTP/1.1\r\nHost: x\r\n", &r) == HTTP_NEED_MORE);
    CHECK(parse("POST /autofocus HTTP/1.1\r\nContent-Length: 10\r\n\r\n{\"a\"", &r) ==
          HTTP_NEED_MORE);
}

static void test_refusals(void)
{
    struct http_request r;
    // Unknown paths, and paths with "..", are 404 whatever the method
    CHECK(parse("GET /etc/passwd HTTP/1.1\r\n\r\n", &r) == 404);
    CHECK(parse("GET /../dashboard/index.html HTTP/1.1\r\n\r\n", &r) == 404);
    CHECK(parse("GET /.. HTTP/1.1\r\n\r\n", &r) == 404);
    CHECK(parse("GET /%2e%2e/x HTTP/1.1\r\n\r\n", &r) == 404);
    CHECK(parse("GET /dashboard/index.html HTTP/1.1\r\n\r\n", &r) == 404);
    CHECK(parse("POST /nothing HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &r) == 404);
    CHECK(parse("GET //status HTTP/1.1\r\n\r\n", &r) == 404);
    CHECK(parse("GET /index.html/ HTTP/1.1\r\n\r\n", &r) == 404);
    // Method not allowed on a known path
    CHECK(parse("POST / HTTP/1.1\r\nContent-Length: 0\r\n\r\n", &r) == 405);
    CHECK(parse("GET /autofocus HTTP/1.1\r\n\r\n", &r) == 405);
    CHECK(parse("DELETE /status HTTP/1.1\r\n\r\n", &r) == 405);
    CHECK(parse("PUT /stream HTTP/1.1\r\n\r\n", &r) == 405);
    // Malformed request lines and headers
    CHECK(parse("\r\n\r\n", &r) == 400);
    CHECK(parse("GET\r\n\r\n", &r) == 400);
    CHECK(parse("GET / HTTP/2.0\r\n\r\n", &r) == 400);
    CHECK(parse("GET /\r\n\r\n", &r) == 400);
    CHECK(parse("get / HTTP/1.1\r\n\r\n", &r) == 400);
    CHECK(parse("GET status HTTP/1.1\r\n\r\n", &r) == 400);
    CHECK(parse("GET / HTTP/1.1\r\nNoColon\r\n\r\n", &r) == 400);
    CHECK(parse("GET / HTTP/1.1\r\n: empty name\r\n\r\n", &r) == 400);
    CHECK(parse("GET / HTTP/1.1\r\nBad\rLine: x\r\n\r\n", &r) == 400);
    CHECK(parse("GET /a\x01 HTTP/1.1\r\n\r\n", &r) == 400);
    CHECK(parse("POST /autofocus HTTP/1.1\r\nContent-Length: 1x\r\n\r\n", &r) == 400);
    CHECK(parse("POST /autofocus HTTP/1.1\r\nContent-Length: -1\r\n\r\n", &r) == 400);
    CHECK(parse("POST /autofocus HTTP/1.1\r\nContent-Length:\r\n\r\n", &r) == 400);
    CHECK(parse("POST /autofocus HTTP/1.1\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\n{}",
                &r) == 400);
    CHECK(parse("POST /autofocus HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", &r) == 400);
    CHECK(parse("GET /status HTTP/1.1\r\nContent-Length: 3\r\n\r\nabc", &r) == 400);
    // POST with no length
    CHECK(parse("POST /autofocus HTTP/1.1\r\n\r\n", &r) == 411);
}

static void test_sizes(void)
{
    struct http_request r;
    // Oversize body: 1 KiB is taken, one byte more is not, whatever arrived
    char text[256];
    snprintf(text, sizeof text, "POST /autofocus HTTP/1.1\r\nContent-Length: %d\r\n\r\n",
             HTTP_BODY_MAX + 1);
    CHECK(parse(text, &r) == 413);
    CHECK(parse("POST /autofocus HTTP/1.1\r\nContent-Length: 99999999999999999999999\r\n\r\n",
                &r) == 413);
    snprintf(text, sizeof text, "POST /autofocus HTTP/1.1\r\nContent-Length: %d\r\n\r\n",
             HTTP_BODY_MAX);
    CHECK(parse(text, &r) == HTTP_NEED_MORE);

    // Oversize request line: 8 KiB with no end of head yet is refused at once
    memcpy(big, "GET /", 5);
    memset(big + 5, 'a', HTTP_HEAD_MAX);
    CHECK(http_parse(big, HTTP_HEAD_MAX, &r) == 413);
    CHECK(http_parse(big, HTTP_HEAD_MAX - 1, &r) == HTTP_NEED_MORE);
    CHECK(http_parse(big, sizeof big, &r) == 413);

    // Oversize headers: many short lines past 8 KiB, the end of head only after the limit
    size_t n = 0;
    n += (size_t)sprintf(big, "GET /status HTTP/1.1\r\n");
    while (n < HTTP_HEAD_MAX + 100)
        n += (size_t)sprintf(big + n, "X-Pad: 0123456789\r\n");
    n += (size_t)sprintf(big + n, "\r\n");
    CHECK(http_parse(big, n, &r) == 413);

    // Just under the limit is taken: the end of head's last byte is byte 8192
    n = (size_t)sprintf(big, "GET /status HTTP/1.1\r\nX-Pad: ");
    memset(big + n, 'p', HTTP_HEAD_MAX - n - 4);
    memcpy(big + HTTP_HEAD_MAX - 4, "\r\n\r\n", 4);
    CHECK(http_parse(big, HTTP_HEAD_MAX, &r) == HTTP_READY && r.head_len == HTTP_HEAD_MAX);
}

static int af(const char *body, struct http_af *a, char *err)
{
    return http_parse_af(body, strlen(body), a, err, 128);
}

static void test_af_body(void)
{
    struct http_af a;
    char err[128];
    CHECK(af("{\"method\":\"clearsweep\",\"centre_um\":-90.65,\"range_um\":4}", &a, err) == 0);
    CHECK(a.method == CS_METHOD_CLEARSWEEP && fabs(a.centre_um + 90.65) < 1e-12 &&
          a.range_um == 4.0);
    CHECK(af(" { \"range_um\" : 2.5e0 , \"method\" : \"stopgo\" , \"centre_um\" : 1E2 } \n",
             &a, err) == 0);
    CHECK(a.method == CS_METHOD_STOPGO && a.centre_um == 100.0 && a.range_um == 2.5);
    CHECK(af("{\"method\":\"flowb\",\"centre_um\":0,\"range_um\":100}", &a, err) == 0 &&
          a.method == CS_METHOD_FLOWB);
    CHECK(af("{\"method\":\"flowb_ramps\",\"centre_um\":-1000,\"range_um\":0.1}", &a, err) == 0 &&
          a.method == CS_METHOD_FLOWB_RAMPS);

    // Bad JSON
    const char *bad_json[] = {
        "", "[]", "{", "{\"method\":\"clearsweep\"", "{\"method\" \"clearsweep\"}",
        "{method:\"clearsweep\",\"centre_um\":1,\"range_um\":1}",
        "{\"method\":\"clearsweep\",\"centre_um\":1,\"range_um\":1,}",
        "{\"method\":\"clearsweep\",\"centre_um\":1,\"range_um\":1}x",
        "{\"method\":\"clearsweep\",\"centre_um\":1,\"range_um\":1}{}",
        "{\"method\":\"clear\\\"sweep\",\"centre_um\":1,\"range_um\":1}",
        "{\"method\":\"clearsweep\",\"centre_um\":01x,\"range_um\":1}",
        "{\"method\":\"clearsweep\",\"centre_um\":1.,\"range_um\":1}",
        "{\"method\":\"clearsweep\",\"centre_um\":.5,\"range_um\":1}",
        "{\"method\":\"clearsweep\",\"centre_um\":1e,\"range_um\":1}",
        "{\"method\":\"clearsweep\",\"centre_um\":\"1\",\"range_um\":1}",
        "{\"method\":\"clearsweep\",\"centre_um\":NaN,\"range_um\":1}",
        "{\"method\":\"clearsweep\",\"centre_um\":{},\"range_um\":1}",
        "{\"method\":7,\"centre_um\":1,\"range_um\":1}",
    };
    for (size_t i = 0; i < sizeof bad_json / sizeof bad_json[0]; i++) {
        int rc = af(bad_json[i], &a, err);
        CHECK(rc == 400);
        if (rc != 400)
            fprintf(stderr, "  taken: %s\n", bad_json[i]);
    }
    // A NUL inside the body is not the end of it
    CHECK(http_parse_af("{\"method\":\"stopgo\",\"centre_um\":1,\"range_um\":1}\0x", 48, &a, err,
                        sizeof err) == 400);

    // Keys: unknown, repeated, missing
    CHECK(af("{\"method\":\"clearsweep\",\"centre_um\":1,\"range_um\":1,\"x\":1}", &a, err) == 400);
    CHECK(strstr(err, "unknown key") != NULL);
    CHECK(af("{\"method\":\"clearsweep\",\"method\":\"stopgo\",\"centre_um\":1,\"range_um\":1}",
             &a, err) == 400);
    CHECK(af("{\"method\":\"clearsweep\",\"centre_um\":1}", &a, err) == 400);
    CHECK(af("{}", &a, err) == 400);

    // Values out of range
    CHECK(af("{\"method\":\"nosuch\",\"centre_um\":1,\"range_um\":1}", &a, err) == 400);
    CHECK(strstr(err, "method must be") != NULL);
    CHECK(af("{\"method\":\"clearsweep\",\"centre_um\":1000.001,\"range_um\":1}", &a, err) == 400);
    CHECK(af("{\"method\":\"clearsweep\",\"centre_um\":-1e400,\"range_um\":1}", &a, err) == 400);
    CHECK(af("{\"method\":\"clearsweep\",\"centre_um\":1,\"range_um\":0}", &a, err) == 400);
    CHECK(af("{\"method\":\"clearsweep\",\"centre_um\":1,\"range_um\":-2}", &a, err) == 400);
    CHECK(af("{\"method\":\"clearsweep\",\"centre_um\":1,\"range_um\":100.5}", &a, err) == 400);
    CHECK(strstr(err, "range_um") != NULL);
    // A long number is refused, not cut short
    CHECK(af("{\"method\":\"clearsweep\",\"centre_um\":1.0000000000000000000000000000000000000000"
             "00000000000000000000000000001,\"range_um\":1}", &a, err) == 400);
}

int main(void)
{
    test_routes();
    test_need_more();
    test_refusals();
    test_sizes();
    test_af_body();
    return TEST_DONE();
}
