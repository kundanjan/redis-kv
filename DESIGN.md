# Design notes

## 1. Why single-threaded?

Redis itself is famously single-threaded for command execution, and we follow
the same reasoning:

- **No locking anywhere.** The entire data path — parse → execute → reply — runs
  on one thread. `INCR` is atomic for free; no mutexes, no atomics, no
  contention. The custom hash table can be torn-free.
- **Predictable latency.** A single event loop removes context switches and
  cache-line bouncing between threads; the worst-case per-command cost is
  bounded and easy to reason about.
- **The bottleneck is the network, not the CPU.** For the command set we
  support, the dominant costs are `recv`/`send` syscalls and string copies.
  Adding threads buys little until we saturate one core — and when we do, the
  fix is event-driven I/O tuning, not threads.
- **The epoll model handles concurrency.** Thousands of idle connections cost
  one `epoll_wait`; non-blocking sockets plus per-connection buffers mean we
  never block on a slow client. Slow consumers push back into their own write
  buffer and we stop reading them (EPOLLOUT gating) instead of stalling the
  loop.

The one compromise: a single compute-heavy command (e.g. an 8 MB SET) briefly
delays others. That matches Redis, which has the same property.

## 2. Why a custom hash table?

`std::unordered_map` was the starting point (per the brief: benchmark, then
replace). Two observations drove the replacement:

1. **Resize latency spikes.** `std::unordered_map` rehashes synchronously when
   the bucket count grows. With millions of keys that is a multi-ms stall —
   exactly the kind of latency outlier a single-threaded server should avoid.
2. **Memory overhead.** `std::unordered_map` allocates a node per entry (~40+ B
   overhead) plus separate bucket array. An open-addressing table stores
   key/value/expiry inline in one slot array: better cache locality, one
   allocation for the whole table, and a cheap contiguous scan for the active
   expiry sweep.

The replacement is an open-addressing table with:

- quadratic probing (h + i + i²/2, power-of-two mask),
- tombstone deletion (lookup does not stop at tombstones — probing must
  continue past them to keep clusters reachable),
- **incremental rehashing**: when load exceeds 0.70, a second, double-sized
  table is allocated and a fixed number of slots (8) is migrated on every
  subsequent operation, so a "resize" is spread out instead of happening at
  once.

### The hard part: incremental rehash × sweeping

Two bugs found here are worth recording (see the git history for the full
trail):

- **Bug 1 — migrated slots became "empty", orphaning keys.** Initially,
  migration set the vacated primary slot to `kEmpty`. Lookup stops at the
  first empty slot, so any *non-migrated* key that probed past that slot became
  unreachable — a silent data-loss bug that only appeared after ~100k inserts
  (the `HashTable.GrowsAndSurvivesManyOps` test caught it). Fix: vacated slots
  become **tombstones**, which lookups skip over, preserving probe-chain
  continuity until the swap completes.
- **Bug 2 — a mid-pass table swap invalidated the sweep.** The active expiry
  sweep uses a forward iterator over slots. Evictions during the sweep call
  `erase`, which advances incremental migration; when migration finished
  mid-pass, the two tables swapped and entries that had not been scanned yet
  landed *behind* the iterator's cursor and were skipped (the
  `Expiry.ActiveSweepRemovesExpired` test caught this as a ~55% drain). Fix:
  the sweep finishes any in-flight rehash before starting a pass, so it always
  runs against one stable table.

Both were found by writing honest tests *before* trusting the implementation,
then instrumenting the table state to confirm the mechanism.

## 3. Networking

- `epoll_create1` (CLOEXEC), level-triggered; one epoll fd for the listener
  and all connections.
- Listener and accepted sockets are non-blocking (`accept4` with
  `SOCK_NONBLOCK | SOCK_CLOEXEC`).
- Per-connection state: `{ fd, inbuf, outbuf, want_out, dead }`.
  - Read: loop `recv` until `EAGAIN`, append to `inbuf`, parse as many complete
    commands as are buffered, execute each (pipelining), append replies to
    `outbuf`; one flush attempt.
  - Write: loop `send` until `EAGAIN`; if we owe bytes, register `EPOLLOUT`
    and resume on the next OUT event; once drained, deregister. Level-triggered
    epoll makes the "register/unregister" bookkeeping trivial.
  - Errors/HUP/abrupt close: cleanup fd, free the connection, remove from the
    epoll set. No leaks (verified with ASan + a 300-connection open/close
    stress loop).
- The epoll wait timeout doubles as the active-expiry timer: every ~25 ms the
  loop runs a 500 µs-bounded sweep, so expiry never needs a second thread.

## 4. Protocol & parser

- RESP2 request framing only: `*N\r\n` then N × `$len\r\ndata\r\n`.
- The parser is incremental: it reports `NeedMore` when a frame is incomplete
  (partial reads), `Complete` with the number of bytes consumed (so the caller
  can re-loop for pipelined commands), or `Error` with a reason for malformed
  input (bad first byte, negative/invalid lengths, missing CRLF, oversized
  bulks >64 MB).
- Replies are built as raw RESP strings: `+OK`, `-ERR ...`, `:N`, `$...`,
  `$-1`, `*0` etc. — byte-identical shapes to Redis for the supported commands.

## 5. Observability

`INFO` reports: `redis_version`, `tcp_port`, uptime, `connected_clients`,
`total_connections_received`, `total_commands_processed`, `keyspace_hits`,
`keyspace_misses`, `expired_keys`, `active_sweeps`, `used_memory` (O(1)
estimate: slot-array overhead + summed key/value bytes), and keyspace counts.
The server also logs startup/shutdown lines with timestamps.
