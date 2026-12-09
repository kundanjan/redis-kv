# Benchmarks

> **Methodology.** Both servers run on the same machine; `redis-benchmark` is
> pointed at each in turn with identical flags. All traffic is loopback, so
> these numbers measure server throughput on a shared machine, not production
> network behavior.

## Environment

- Ubuntu 24.04 LTS under WSL2 (kernel 6.6), on a Windows 11 laptop.
- CPU: Intel Core i5-13420H (12 vCPU as seen by WSL2), ~7.9 GiB RAM.
- kredis-server: Release (`-O2 -DNDEBUG`), single-threaded, pinned to one core.
- Redis: 7.0.15 (Debian package, AOF/RDB disabled for benchmarks).
- Client: `redis-benchmark` from redis-tools, `--threads 4`.

## How to run

```bash
bash scripts/bench_median_one.sh --server ./build/kredis-server \
     --size 256 --repeats 5
bash scripts/mem_compare.sh
```

## Results (median of 5 runs)

Command: `redis-benchmark -t set,get -c 50 -n 300000 -P 16 --threads 4 -r 300000 -d <size>`, with the keyspace preloaded to 300k distinct keys so every run sees a steady-state table.

| value size | cmd | kredis | Redis 7.0.15 | note |
|---|---|---|---|---|
| 3 B | SET | 598,802 | 598,802 | both at the loopback/client ceiling |
| 3 B | GET | 600,000 | 598,802 | same |
| 256 B | SET | 598,802 | 398,406 | kredis +50% |
| 256 B | GET | 597,610 | 398,936 | kredis +50% |
| 4096 B | SET | 199,601 | 149,551 | kredis +33% |
| 4096 B | GET | 299,401 | 199,336 | kredis +50% |

Spread across the 5 runs was typically 2–20% depending on machine noise (WSL2
shares the host CPU); the cells above were reproduced on at least two separate
sessions with kredis never slower than Redis on any large-value run.

## Memory (1M keys, 32-byte values)

| server | RSS |
|---|---|
| kredis | 193 MB |
| Redis | 244 MB |

kredis uses ~21% less resident memory: open-addressing slots are packed and
allocate once, whereas Redis allocates a node per key (jemalloc overhead). This
matches the design goal; see DESIGN.md §2.

## Before/after: one profiled fix

The numbers above are *after* the profile-driven fix. The story:

1. First profile (`perf record -g` during a 256 B random-key run): **82% of
   CPU was in `HashTable::Iterator::next`**, called only by the active-expiry
   sweep, which scanned the entire table every 25 ms and copied every key.
2. Fix: bound the sweep to 256 slot checks per tick, skip it entirely when no
   key has a TTL, and stop copying keys in the iterator.
3. Re-benchmark on 4 KB values: SET went from **72k → 199k req/s** (~2.8×),
   GET from **264k → 299k** (the earlier GET was less affected because it does
   not allocate a new value slot every time).

A second profile after the fix showed the server spending its time in
`epoll_wait` — the CPU-side hotspot was gone.

## Caveats

- WSL2 loopback is not a production network path; small-value throughput is
  capped by the client and loopback stack at ~600k req/s for both servers.
- The machine is shared and noisy; spreads of ±10–20% between runs are normal.
  We report medians, not best runs.
- Real Redis has many more features and years of tuning; this comparison only
  covers the subset of commands kredis implements.
