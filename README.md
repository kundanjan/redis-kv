# kredis — a Redis-compatible KV server in C++ (epoll)

A single-threaded, non-blocking, RESP2-compatible key-value server built on
`epoll`, from scratch. The contract is **wire compatibility**: an unmodified
`redis-cli` and `redis-benchmark` work against it.

```
                                  ┌───────────────────────────────┐
                                  │         kredis-server         │
   redis-cli / bench              │                               │
   ─────────────▶  TCP 6379  ──▶  │  epoll event loop (1 thread)  │
                                  │    │        │        │        │
                                  │    ▼        ▼        ▼        │
                                  │  accept    read/    timer     │
                                  │           write    (sweep)   │
                                  │    │        │        │        │
                                  │    ▼        ▼        ▼        │
                                  │  Conn     RESP2    lazy+active│
                                  │  table   parser    expiry     │
                                  │              │                │
                                  │              ▼                │
                                  │     command dispatcher         │
                                  │              │                │
                                  │              ▼                │
                                  │   Store (custom hash table,   │
                                  │   incremental rehashing)      │
                                  └───────────────────────────────┘
```

## Why this design

See [DESIGN.md](DESIGN.md) for the full write-up (single-threaded event loop,
custom hash table, and a bug hunt story).

## Requirements

- Linux (the network server uses `epoll`/`accept4`; the portable core — RESP
  parser, store, hash table — also compiles on Windows/MinGW, where you get the
  library and unit tests but not the server binary).
- CMake ≥ 3.20, a C++17 compiler.
- For the comparison/benchmark scripts: real `redis-server` + `redis-benchmark`
  (`apt-get install redis-server redis-tools`).

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

Produces `build/kredis-server` and the test binary `build/tests/kredis_tests`.

## Run

```bash
./build/kredis-server --port 6379            # default 0.0.0.0:6379
./build/kredis-server --host 127.0.0.1 --port 6390
```

```bash
redis-cli -p 6379 ping        # PONG
redis-cli -p 6379 set k v     # OK
redis-cli -p 6379 get k       # "v"
redis-benchmark -h 127.0.0.1 -p 6379 -t set,get -c 50 -n 1000000 -P 16
```

A Dockerfile is included:

```bash
docker build -t kredis .
docker run --rm -p 6379:6379 kredis --port 6379
```

## Tests

```bash
ctest --test-dir build --output-on-failure          # unit tests
python3 tests/integration_test.py --server ./build/kredis-server
bash scripts/compare_with_redis.sh --server ./build/kredis-server \
     --our-port 6390 --redis-port 6379              # diff vs real Redis
bash scripts/bench.sh --server ./build/kredis-server # benchmark comparison
```

Sanitizer build:

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build-asan -j$(nproc)
ctest --test-dir build-asan --output-on-failure
```

Fuzzing the RESP parser (requires clang):

```bash
clang++ -std=c++17 -fsanitize=fuzzer,address,undefined -O1 -g \
  -Isrc src/resp.cpp tests/fuzz_resp.cpp -o fuzz_resp
./fuzz_resp -max_len=65536 -runs=1000000
```

CI (GitHub Actions) builds with `-Wall -Wextra`, runs unit + integration tests,
compares output against real Redis, and repeats everything under ASan/UBSan.
![CI](https://github.com/kundanjan/redis-kv/actions/workflows/ci.yml/badge.svg)

## Benchmarks

Full methodology and raw data in [BENCHMARKS.md](BENCHMARKS.md). Same machine,
same flags, loopback (WSL2 Ubuntu 24.04, Intel i5-13420H), 5 runs per cell,
median reported. `redis-benchmark -t set,get -c 50 -n 300000 -P 16 --threads 4 -r 300000`.

| value size | cmd | kredis (req/s) | Redis 7.0.15 (req/s) |
|---|---|---|---|
| 3 B | SET | 598,802 | 598,802 |
| 3 B | GET | 600,000 | 598,802 |
| 256 B | SET | 598,802 | 398,406 |
| 256 B | GET | 597,610 | 398,936 |
| 4096 B | SET | 199,601 | 149,551 |
| 4096 B | GET | 299,401 | 199,336 |

At small value sizes both servers hit the WSL2 loopback/client ceiling, so the
difference shows at larger values: **kredis is ~30–50% faster than Redis on
4 KB values** in this environment, and uses less memory for the same dataset:

| 1M keys, 32 B values | RSS |
|---|---|
| kredis | 193 MB |
| Redis | 244 MB |

An earlier profile pass found and fixed a major hot spot (the active-expiry
sweep scanning the whole table every 25 ms): see [DESIGN.md](DESIGN.md), §3.

## Supported commands

| Command | Notes |
|---|---|
| `PING [msg]` | `+PONG` / bulk echo |
| `ECHO msg` | bulk echo |
| `SET key value [EX s|PX ms]` | stores value, optional expiry |
| `GET key` | bulk or null |
| `DEL key [key ...]` | count deleted |
| `EXISTS key [key ...]` | count present |
| `EXPIRE key seconds` | `1`/`0`; seconds ≤ 0 deletes |
| `TTL key` | seconds, `-1` no expiry, `-2` missing |
| `INCR key` / `DECR key` | atomic (single-threaded), preserves TTL |
| `COMMAND` | stub (empty array) for clients handshake |
| `CONFIG GET/SET` | stub, for redis-cli/benchmark |
| `CLIENT SETINFO/SETNAME/GETNAME` | stubs used by redis-cli 7+ |
| `INFO` | server/clients/stats/memory/keyspace sections |
| `DBSIZE`, `FLUSHALL`, `FLUSHDB`, `QUIT` | convenience |
| anything else | `-ERR unknown command '...'` |
| wrong arity | `-ERR wrong number of arguments for '...' command` |

### Expiry model

- **Lazy**: an expired key is expunged the first time an operation touches it.
- **Active**: every ~25 ms the epoll timer triggers a sweep with a 500 µs time
  budget per tick, so it never stalls the event loop. The sweep runs against a
  stable table (any in-flight incremental rehash is finished first).

### Protocol details

- RESP2 arrays of bulk strings only (request side), as in real Redis.
- Partial reads, pipelining, and multi-MB values handled; each connection has a
  read buffer, a write buffer, and a parser state.
- Malformed input gets `-ERR Protocol error: ...` followed by a close; the
  server never crashes and keeps serving other connections.

## Benchmarks

Results and methodology (same machine, same flags, loopback caveat) live in
[BENCHMARKS.md](BENCHMARKS.md). We do not promise parity — we record honest
numbers and explain the gap.

## Limitations / future work

Out of scope by design (see the project brief):

- Persistence (RDB/AOF) — would connect naturally to the storage engine.
- Replication, clustering, pub/sub, transactions, Lua scripting.
- Data types beyond strings (lists, hashes, sets, sorted sets, streams).
- RESP3 (`HELLO`) and `CONFIG GET` with real config values (stubbed).
- `SET` options other than `EX`/`PX` (no `NX`/`XX`/`GET`/`KEEPTTL`).
- Edge-triggered epoll (level-triggered used; simpler and sufficient).

## Layout

```
src/          core library (parser, table, store, commands) + epoll server
tests/        GoogleTest units + Python wire-level integration suite
scripts/      transcript comparison and redis-benchmark harness
.github/workflows/ci.yml
```
