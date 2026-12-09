#!/usr/bin/env bash
# Kill any RDB fork, disable persistence, and flush the test Redis so it
# stops thrashing memory during benchmarks.
set -u
pkill -f redis-rdb-bgsave 2>/dev/null || true
sleep 1
redis-cli -p 6379 CONFIG SET save ""
redis-cli -p 6379 CONFIG SET appendonly no
redis-cli -p 6379 FLUSHALL
sleep 2
free -h | head -2
if pgrep -f redis-rdb-bgsave > /dev/null; then echo bgsave-still-running; else echo no-bgsave; fi
