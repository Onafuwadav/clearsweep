#!/usr/bin/env python3
# httpd_check.py --port <n>: checks the running demo's httpd from the host; prints each check.
import argparse
import http.client
import json
import socket
import sys
import time

HOST = "127.0.0.1"
results = []


def check(ok, what):
    results.append(bool(ok))
    print(("  ok    " if ok else "  FAIL  ") + what, flush=True)


# Takes raw request bytes; sends them on a new connection and returns the reply's status code
# (0 if none came within timeout_s), and the whole reply text.
def raw(port, data, timeout_s=10.0, pause_s=0.0):
    s = socket.create_connection((HOST, port), timeout=timeout_s)
    try:
        try:
            if data:
                s.sendall(data)
        except OSError:
            # httpd may refuse and close before the whole request is sent; its reply is read
            pass
        if pause_s:
            time.sleep(pause_s)
        got = b""
        while True:
            try:
                chunk = s.recv(65536)
            except (socket.timeout, OSError):
                break
            if not chunk:
                break
            got += chunk
    finally:
        s.close()
    text = got.decode("utf-8", "replace")
    parts = text.split(" ", 2)
    code = int(parts[1]) if len(parts) > 1 and parts[1].isdigit() else 0
    return code, text


def get(port, path):
    c = http.client.HTTPConnection(HOST, port, timeout=10)
    c.request("GET", path)
    r = c.getresponse()
    body = r.read()
    c.close()
    return r.status, r.getheader("Content-Type", ""), body


def post_af(port, body):
    c = http.client.HTTPConnection(HOST, port, timeout=90)
    c.request("POST", "/autofocus", body=body, headers={"Content-Type": "application/json"})
    r = c.getresponse()
    data = r.read()
    c.close()
    return r.status, data


class Stream:
    # One /stream connection read event by event.
    def __init__(self, port):
        self.c = http.client.HTTPConnection(HOST, port, timeout=30)
        self.c.request("GET", "/stream")
        self.r = self.c.getresponse()

    # Returns the next event as (name, parsed JSON), name "message" for a record.
    def next(self):
        name, data = "message", None
        while True:
            line = self.r.fp.readline()
            if not line:
                raise EOFError("the stream closed")
            line = line.decode("utf-8").rstrip("\n")
            if line.startswith("event: "):
                name = line[7:]
            elif line.startswith("data: "):
                data = json.loads(line[6:])
            elif line == "" and data is not None:
                return name, data

    def close(self):
        self.c.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, required=True)
    port = ap.parse_args().port

    print("== GET /")
    code, ctype, body = get(port, "/")
    page = body.decode("utf-8", "replace")
    check(code == 200 and ctype.startswith("text/html") and page.startswith("<!DOCTYPE html>"),
          "GET / gives the page (%d, %s, %d bytes)" % (code, ctype, len(body)))
    check("://" not in page and "src=" not in page and "<link" not in page,
          "the page links to nothing outside itself")

    print("== GET /status")
    code, ctype, body = get(port, "/status")
    try:
        st = json.loads(body)
    except ValueError:
        st = None
    check(code == 200 and ctype == "application/json" and isinstance(st, dict),
          "GET /status is JSON (%d)" % code)
    st = st or {}
    check(set(st) == {"scan", "superd", "ring", "autofocus"},
          "it has scan, superd, ring and autofocus: %s" % sorted(st))
    scan = st.get("scan") or {}
    check(scan.get("tiles") == 20 and 1 <= scan.get("next_pos", 0) <= 21 and
          isinstance(scan.get("recent"), list),
          "scan progress: next_pos %s of %s tiles" % (scan.get("next_pos"), scan.get("tiles")))
    sup = st.get("superd") or {}
    check(isinstance(sup.get("pings"), int) and isinstance(sup.get("restarts"), int),
          "superd's counters: %s pings, %s restarts" % (sup.get("pings"), sup.get("restarts")))
    ring = st.get("ring") or {}
    check(isinstance(ring.get("write_count"), int), "the ring's write counter: %s" %
          ring.get("write_count"))

    print("== GET /stream during the scan")
    s = Stream(port)
    frames, statuses, ends, bad = [], 0, 0, 0
    t_end = time.monotonic() + 30
    while time.monotonic() < t_end and (len(frames) < 5 or statuses < 1 or ends < 1):
        name, d = s.next()
        if name == "status":
            statuses += 1
        elif name == "message" and d.get("kind") == "frame":
            frames.append(d)
            if not (isinstance(d.get("frame"), int) and "z_um" in d and "score" in d):
                bad += 1
        elif name == "message" and d.get("kind") == "sweep_end":
            ends += 1
    s.close()
    ns = [f["n"] for f in frames]
    check(len(frames) >= 5 and bad == 0, "%d frame records, each with frame, z_um and score"
          % len(frames))
    check(ns == sorted(ns) and len(set(ns)) == len(ns), "records come in order, none twice")
    check(statuses >= 1 and ends >= 1, "%d status events and %d sweep ends" % (statuses, ends))

    print("== POST /autofocus while the scan sweeps")
    s = Stream(port)
    codes = []
    for _ in range(8):
        # The first frame of a sweep: focusd is mid-sweep for the next few hundred ms.
        while True:
            name, d = s.next()
            if name == "message" and d.get("kind") == "frame":
                break
        code, data = post_af(port, json.dumps({"method": "clearsweep", "centre_um": d["z_um"],
                                               "range_um": 4.0}))
        codes.append(code)
        if code == 409:
            check(json.loads(data).get("status") == "busy", "the 409's body says busy: %s" %
                  data.decode())
            break
        # Not mid-sweep after all: wait for this sweep to end before trying again.
        while True:
            name, d = s.next()
            if name == "message" and d.get("kind") == "sweep_end":
                break
    s.close()
    check(409 in codes and all(c in (200, 409) for c in codes),
          "a POST during a sweep gets 409 (replies: %s)" % codes)
    code, _, body = get(port, "/status")
    af = json.loads(body).get("autofocus") or {}
    check(af.get("http") == codes[-1], "/status keeps the last autofocus result: %s" % af)

    print("== refusals")
    code, _ = raw(port, b"GET /../dashboard/index.html HTTP/1.1\r\n\r\n")
    check(code == 404, "a path with '..': %d (expected 404)" % code)
    code, _ = raw(port, b"GET /favicon.ico HTTP/1.1\r\n\r\n")
    check(code == 404, "an unknown path: %d (expected 404)" % code)
    code, _ = raw(port, b"GET /autofocus HTTP/1.1\r\n\r\n")
    check(code == 405, "GET /autofocus: %d (expected 405)" % code)
    code, _ = raw(port, b"POST /status HTTP/1.1\r\nContent-Length: 0\r\n\r\n")
    check(code == 405, "POST /status: %d (expected 405)" % code)
    code, _ = raw(port, b"GET /" + b"a" * 9000 + b" HTTP/1.1\r\n\r\n")
    check(code == 413, "a 9000-byte request line: %d (expected 413)" % code)
    code, _ = raw(port, b"GET /status HTTP/1.1\r\n" + b"X-Pad: 0123456789\r\n" * 500 + b"\r\n")
    check(code == 413, "headers past 8 KiB: %d (expected 413)" % code)
    code, _ = raw(port, b"POST /autofocus HTTP/1.1\r\nContent-Length: 1025\r\n\r\n" + b"{" * 1025)
    check(code == 413, "a 1025-byte body: %d (expected 413)" % code)
    for body, what in ((b'{"method":"clearsweep","centre_um":-90', "bad JSON"),
                       (b'{"method":"clearsweep","centre_um":-90,"range_um":500}',
                        "range 500 um"),
                       (b'{"method":"sideways","centre_um":-90,"range_um":4}', "unknown method")):
        req = b"POST /autofocus HTTP/1.1\r\nContent-Length: %d\r\n\r\n%s" % (len(body), body)
        code, text = raw(port, req)
        check(code == 400, "%s: %d (expected 400): %s" % (what, code, text.split("\r\n\r\n")[-1]))
    code, _ = raw(port, b"GET /status HTTP/1.1\r\n", timeout_s=10)
    check(code == 408, "a request left unfinished: %d after 5 s (expected 408)" % code)

    print("== at most 4 clients")
    idle = [socket.create_connection((HOST, port), timeout=10) for _ in range(4)]
    time.sleep(0.5)
    code, _ = raw(port, b"GET /status HTTP/1.1\r\n\r\n")
    for c in idle:
        c.close()
    check(code == 503, "a fifth connection while 4 are open: %d (expected 503)" % code)

    failed = results.count(False)
    print("httpd_check: %d passed, %d failed" % (results.count(True), failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
