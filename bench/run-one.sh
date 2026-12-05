#!/bin/sh
# bench/run-one.sh <config file> <output CSV>: runs in the QNX guest, from the folder that holds
# server, hog, client and run-info.txt (bench/run.sh copies them there). One benchmark run:
#   1. start the server and wait until it has written its address file;
#   2. start the hog;
#   3. run the client, which sends the requests and writes the CSV;
#   4. stop the hog and the server (SIGTERM), which print their own summaries.
# Exits with the client's exit code, or 1 if the server never became ready.
conf=$1
out=$2
if [ -z "$conf" ] || [ -z "$out" ]; then
    echo "usage: run-one.sh <config file> <output CSV>" >&2
    exit 2
fi
addr=server-address.$$
rm -f "$out" "$addr"

./server -c "$conf" -a "$addr" &
spid=$!
tries=0
while [ ! -s "$addr" ]; do
    tries=$((tries + 1))
    if [ "$tries" -gt 10 ] || ! kill -0 "$spid" 2>/dev/null; then
        echo "run-one.sh: the server did not become ready" >&2
        kill "$spid" 2>/dev/null
        wait
        rm -f "$addr"
        exit 1
    fi
    sleep 1
done

./hog -c "$conf" &
hpid=$!

./client -c "$conf" -a "$addr" -r run-info.txt -o "$out"
rc=$?

kill "$hpid" "$spid" 2>/dev/null
wait
rm -f "$addr"
exit "$rc"
