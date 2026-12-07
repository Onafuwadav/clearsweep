# superd: the supervisor (task 11: the loader part only)

Builds the shared-memory frame store from the converted frames, then starts `camd` with
`posix_spawn()`. Supervision (restarts, pings, waiting for the camera, priority 60) is task 13.
How it works, its options and every QNX call it makes: the comment at the top of `superd.c`.
The store's layout: `include/clearsweep.h`, "The frame store".

```
superd -c <config file> -f <frames folder> -l <stacks.conf> [-s <store name>]
       [-x <camd program>] [-o <log folder> -r <run-info.txt> -p <ping shm>]
```

- `-f` is the folder `tools/convert.py` wrote (`index.txt` and the `.raw` frames); `-l` lists
  the stacks to load. `make deploy-frames` copies both into the guest, as
  `/data/clearsweep/frames/` and `/data/clearsweep/stacks.conf` (`GUEST_WORK_DIR` in
  `qnx/config.sh`), copying the frames only once.
- `-s` is the store's shared-memory name; default `/clearsweep-frames`.
- `-x` is the `camd` program; default `camd` in `superd`'s own folder.
- `-o`, `-r` and `-p` are passed on to `camd` for its log.

## stacks.conf

One entry per line: `<stack>` loads every tile of that stack in `index.txt`
(`tile_example`, `zea/8` or `USAF/11`); `<stack> <x> <y>` loads one tile, at that position in
steps as `index.txt` gives it. `#` starts a comment. Unknown stacks or tiles, a tile listed
twice and an empty list are refused, with the file and line named (`lib/store/store.h` has the
full rules). Tiles keep the numbers `lib/tiles` gives them over the whole `index.txt`, the
numbers `staged` reports.

## The store is built once

If a store of that name already exists, is ready, passes `store_check()` and was built from the
same `index.txt` and `stacks.conf` text (its `source_hash`), `superd` uses it as it is and says
"reused". Otherwise it removes the name and builds a new store, with the ready flag set last.
On stop it leaves the store in place for the next run; it lasts until the guest restarts or it
is removed (`rm /dev/shmem/clearsweep-frames` in the guest).

## Config keys

None yet. Any `superd.*` key, or an unknown `run.*` key, is refused at start, and `superd`
exits 1. `run.base_seed` and `run.repeat` are required, as in every process.

## Test

`tests/qnx/test_camd.c` starts `superd` with its own small frames folder and checks the build,
the reuse and the rebuild after `stacks.conf` changes.
