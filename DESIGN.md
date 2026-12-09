# Design notes

## 1. Why single-threaded?

Redis itself is famously single-threaded for command execution. I follow the
same line of reasoning:

- **No locks anywhere.** The whole data path — parse → execute → reply — runs on
  one thread, so `INCR` is atomic for free, and the custom hash table never
  needs synchronization.
- **Predictable latency.** One event loop means no context switches, no cache
  bouncing, and a bounded per-command cost that is easy to reason about.
- **The network is the bottleneck, not the CPU.** For this command set the
  dominant costs are `recv`/`send` syscalls and value copies. Threads only help
  once one core is saturated, and then the right fix is I/O tuning, not
  threads.
- **The epoll model handles concurrency.** Thousands of idle connections cost
  one `epoll_wait`; non-blocking sockets plus per-connection buffers mean a
  slow client never stalls the loop. It just accumulates in its write buffer
  until EPOLLOUT fires.

The one compromise: a compute-heavy command (say an 8 MB SET) briefly delays
others. Redis has exactly the same property, so I accept it.

## 2. Why a custom hash table?

I started with `std::unordered_map`, benchmarked it, and replaced it. Two
observations drove the decision:

1. **Resize latency spikes.** `std::unordered_map` rehashes synchronously when
   the bucket count grows. With millions of keys that is a multi-ms stall —
   the worst kind of latency outlier for a single-threaded server.
2. **Memory overhead.** `std::unordered_map` allocates one node per entry
   (~40+ B overhead) plus a separate bucket array. An open-addressing table
   keeps key/value/expiry inline in one slot array: better cache locality, one
   allocation for the whole table, and a cheap contiguous scan for the active
   expiry sweep.

The replacement is an open-addressing table with:

- quadratic probing (h + i + i²/2, power-of-two mask),
- tombstone deletion — lookup must keep probing past tombstones so clusters
  stay reachable,
- **incremental rehashing**: at load 0.70 a second, double-sized table is
  allocated and 8 slots are migrated on every subsequent operation. A resize
  is spread across many commands instead of blocking for milliseconds.

### The hard part: incremental rehash × sweeping

Two bugs in this area are worth writing down (both are visible in the git
history):

- **Bug 1 — migrated slots became "empty", and keys vanished.** Migration set
  the vacated primary slot to `kEmpty`. But lookup stops at the first empty
  slot, so any non-migrated key that had probed past that slot became
  unreachable — silent data loss that only appeared after ~100k inserts. The
  `HashTable.GrowsAndSurvivesManyOps` test caught it. Fix: vacated slots become
  tombstones, which lookups skip over, preserving probe-chain continuity until
  the swap completes.
- **Bug 2 — a mid-pass table swap invalidated the expiry sweep.** The active
  expiry sweep uses a forward iterator over slots. Evictions during the sweep
  call `erase`, which advances incremental migration; when migration finished
  mid-pass, the two tables swapped and unscanned entries landed *behind* the
  iterator. The test `Expiry.ActiveSweepRemovesExpired` caught this as only
  ~55% of expired keys being cleaned. Fix: the sweep finishes any in-flight
  rehash before starting a pass, so it always runs against one stable table.

## 3. Where the profile pointed (and what changed)

Before the first benchmark I assumed the hot path was string copies and reply
building. The first `perf record` said otherwise: **82% of CPU was in
`HashTable::Iterator::next`, called only by the active-expiry sweep.** Every
25 ms the sweep scanned the *entire* table — millions of slot checks per second
at 100k keys — and copied every key string it visited, even when nothing was
expired. That overhead was worse than the actual request parsing.

Fixes:

- The sweep now checks at most **256 slots per tick** and skips entirely when no
  key carries a TTL. Lazy expiry still guarantees correctness; active expiry is
  just a bounded clean-up pass.
- The iterator no longer copies keys. It returns slot pointers; the store only
  copies a key when it is actually deleting it.

The effect on the 4 KB-value SET benchmark: from ~72k req/s to ~200k req/s
(~2.8×) on the same machine. A second profile then showed the server mostly
waiting in `epoll_wait`, i.e. the CPU-side hot spot was gone.

## 4. Networking

- `epoll_create1` (CLOEXEC), level-triggered; one epoll fd for the listener
  and all connections.
- Listener and accepted sockets are non-blocking (`accept4` with
  `SOCK_NONBLOCK | SOCK_CLOEXEC`).
- Per-connection state: `{ fd, inbuf, outbuf, want_out, dead }`.
  - Read: loop `recv` until `EAGAIN`, append to `inbuf`, parse as many
    complete commands as are buffered, execute each (pipelining), append
    replies to `outbuf`; one flush attempt.
  - Write: loop `send` until `EAGAIN`; if bytes remain, register `EPOLLOUT`
    and resume on the next OUT event; once drained, deregister. Level-triggered
    epoll keeps this bookkeeping trivial.
  - Errors/HUP/abrupt close: cleanup fd, free the connection, remove it from
    the epoll set (the ASan-clean 300-connection open/close stress loop
    passes).
- The epoll wait timeout doubles as the active-expiry timer. The sweep is
  budgeted (see above), so it never stalls the loop.

## 5. Protocol & parser

- RESP2 request framing: `*N\r\n` then N × `$len\r\ndata\r\n`. Inline
  commands (`PING\r\n`, `SET k v\r\n`) are also accepted, since
  redis-benchmark --threads uses them for handshake probes.
- The parser is incremental: `NeedMore` for a partial frame (partial reads),
  `Complete` with bytes consumed (so the caller re-loops for pipelined
  commands), or `Error` with a reason for malformed input (bad first byte,
  negative/invalid lengths, missing CRLF, oversized bulks >64 MB).
- `libFuzzer` ran 12M+ executions against the parser under ASan/UBSan with
  zero crashes. The harness is `tests/fuzz_resp.cpp`.

## 6. Observability

`INFO` reports `redis_version`, `tcp_port`, uptime, `connected_clients`,
`total_connections_received`, `total_commands_processed`, `keyspace_hits`,
`keyspace_misses`, `expired_keys`, `active_sweeps`, `used_memory` (O(1)
estimate), and keyspace counts. The server also logs startup/shutdown lines.
