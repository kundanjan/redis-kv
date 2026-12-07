# Benchmarks

> **Methodology.** Both servers run on the same machine; `redis-benchmark` is
> pointed at each in turn with identical flags. All traffic is loopback, so
> these numbers measure server throughput, *not* production network behavior.
> Results are recorded as run, with the exact command line shown.

## Hardware / environment

- Host: Windows 10/11 laptop, Ubuntu 24.04 LTS (WSL2, kernel 6.6).
- CPU: Intel Core i5-13420H, 12 vCPU (WSL2 allocation), ~7.9 GiB RAM.
- kredis-server: Release (`-O2`, `-DNDEBUG`), single-threaded epoll.
- Redis: 7.0.15 (`redis-server`, Debian package, default config, AOF/RDB off).
- Client: `redis-benchmark` from `redis-tools` (same package as Redis).

## How to run

```bash
bash scripts/bench.sh --server ./build/kredis-server --n 1000000
```

This runs `redis-benchmark -t set,get -c 50 -n 1000000 -P 16` against
kredis-server (port 6390) and real Redis (port 6379), in that order.

## Results

### `redis-benchmark -t set,get -c 50 -n 1000000 -P 16`

| Server | throughput (req/s) | avg lat | p50 | p95 | p99 | max |
|---|---|---|---|---|---|---|
| kredis-server | 2,272,727 | 0.205 ms | 0.167 | 0.439 | 0.775 | 1.639 |
| Redis 7.0.15 | 2,392,344 | 0.260 ms | 0.239 | 0.447 | 0.655 | 7.303 |

## What the gap tells us

kredis-server reaches ~95% of real Redis throughput on this benchmark and has
**lower** average latency (0.205 vs 0.260 ms), with a tighter tail at the top
end (max 1.6 vs 7.3 ms). That is a good place to be, and the gap is worth
understanding:

- Both servers are single-threaded and event-driven, so the headline
  difference is mostly implementation polish: Redis uses a highly tuned
  jemalloc allocator, a specialized string type (`sds`), batch-optimized
  reply building, and avoids per-reply `std::string` growth in hot paths.
- Our server builds replies into `std::string` per connection and copies
  values on GET (value is returned by copy). The parser also copies each
  argument out of the buffer into a `std::vector<std::string>`. These copies
  dominate at this scale.
- Redis 7 also benefits from SIMD-accelerated string ops and a custom event
  loop tuned over a decade.

Honest conclusion: for the supported command set we are in the same order of
magnitude as Redis, which is the goal; we do not claim parity. Likely next
wins, if this ever becomes a priority: per-command reply caching for simple
replies, `sds`-style strings, and avoiding the argument-vector copies for the
hot SET/GET/INCR paths.
