#!/usr/bin/env bash
# Run the same transcript against kredis-server and real Redis, normalize, diff.
# Usage:
#   bash scripts/compare_with_redis.sh --server ./build/kredis-server \
#        [--our-port 6390] [--redis-port 6379] [--redis-host 127.0.0.1]
set -euo pipefail

OUR_PORT=6390
REDIS_PORT=6379
REDIS_HOST=127.0.0.1
SERVER=

while [[ $# -gt 0 ]]; do
  case "$1" in
    --server) SERVER="$2"; shift 2 ;;
    --our-port) OUR_PORT="$2"; shift 2 ;;
    --redis-port) REDIS_PORT="$2"; shift 2 ;;
    --redis-host) REDIS_HOST="$2"; shift 2 ;;
    *) echo "unknown arg: $1" >&2; exit 2 ;;
  esac
done

[[ -n "$SERVER" ]] || { echo "--server is required" >&2; exit 2; }
[[ -x "$SERVER" ]] || { echo "server binary not executable: $SERVER" >&2; exit 2; }

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

"$SERVER" --host 127.0.0.1 --port "$OUR_PORT" &
SERVER_PID=$!
cleanup() { kill "$SERVER_PID" 2>/dev/null || true; wait "$SERVER_PID" 2>/dev/null || true; }
trap cleanup EXIT

for i in $(seq 1 100); do
  if python3 -c "import socket,sys; s=socket.create_connection(('127.0.0.1',$OUR_PORT),0.2); s.close()" 2>/dev/null; then
    break
  fi
  sleep 0.05
done

# Start both sides from the same clean state (Redis may hold keys from
# earlier benchmark runs; our server starts empty by definition).
redis-cli -h "$REDIS_HOST" -p "$REDIS_PORT" FLUSHALL >/dev/null 2>&1 || true

python3 scripts/transcript.py --host 127.0.0.1 --port "$OUR_PORT" > "$TMP/ours.txt"
python3 scripts/transcript.py --host "$REDIS_HOST" --port "$REDIS_PORT" > "$TMP/redis.txt"

# Commands that are intentionally stubbed or unsupported (documented in the
# README). Their replies are allowed to differ from real Redis. Everything
# else must match byte-for-byte after normalization.
KNOWN_DIFF='^STRLEN |^COMMAND |^CONFIG '

grep -Ev "$KNOWN_DIFF" "$TMP/redis.txt" > "$TMP/redis.filtered"
grep -Ev "$KNOWN_DIFF" "$TMP/ours.txt" > "$TMP/ours.filtered"

if diff -u "$TMP/redis.filtered" "$TMP/ours.filtered" > "$TMP/diff.txt"; then
  echo "OK: kredis-server matches real Redis on all supported commands"
  echo "(allowed differences: $(echo "$KNOWN_DIFF" | tr -d '^| ') are stubbed/unsupported)"
else
  echo "FAIL: transcript differs from real Redis:" >&2
  cat "$TMP/diff.txt" >&2
  exit 1
fi
