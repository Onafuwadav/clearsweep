#!/bin/sh
# run-one.sh <config> <csv>, in the guest: server, hog, then client; exits with the client's code.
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
