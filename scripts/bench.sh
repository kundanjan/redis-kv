#!/usr/bin/env bash
# Benchmark kredis-server vs real Redis with the same redis-benchmark flags.
# Usage:
#   bash scripts/bench.sh --server ./build/kredis-server \
#        [--our-port 6390] [--redis-port 6379] [--n 1000000]
set -euo pipefail

OUR_PORT=6390
REDIS_PORT=6379
N=1000000
SERVER=

while [[ $# -gt 0 ]]; do
  case "$1" in
    --server) SERVER="$2"; shift 2 ;;
    --our-port) OUR_PORT="$2"; shift 2 ;;
    --redis-port) REDIS_PORT="$2"; shift 2 ;;
    --n) N="$2"; shift 2 ;;
    *) echo "unknown arg: $1" >&2; exit 2 ;;
  esac
done

[[ -n "$SERVER" ]] || { echo "--server is required" >&2; exit 2; }
command -v redis-benchmark >/dev/null || { echo "redis-benchmark not found" >&2; exit 2; }

echo "== redis-benchmark: -t set,get -c 50 -n $N -P 16 =="

for spec in "kredis $OUR_PORT $SERVER" "redis $REDIS_PORT -"; do
  read -r label port srv <<< "$spec"
  if [[ "$srv" != "-" ]]; then
    "$srv" --host 127.0.0.1 --port "$port" &
    SRV_PID=$!
    trap "kill $SRV_PID 2>/dev/null || true" EXIT
    for i in $(seq 1 100); do
      if python3 -c "import socket; s=socket.create_connection(('127.0.0.1',$port),0.2); s.close()" 2>/dev/null; then
        break
      fi
      sleep 0.05
    done
  fi
  echo "--- $label ---"
  redis-benchmark -h 127.0.0.1 -p "$port" -t set,get -c 50 -n "$N" -P 16
  if [[ "$srv" != "-" ]]; then
    kill "$SRV_PID" 2>/dev/null || true
    wait "$SRV_PID" 2>/dev/null || true
  fi
done
