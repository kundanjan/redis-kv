#!/usr/bin/env bash
# Rigorous benchmark matrix: random keys, value-size sweep, pinned cores,
# multi-threaded client, 5 repeats for the headline config.
# Usage:
#   bash scripts/bench_matrix.sh --server ./build/kredis-server \
#        [--our-port 6390] [--redis-port 6379]
set -u

OUR_PORT=6390
REDIS_PORT=6379
SERVER=
REPEATS=5
OUTDIR=bench_results
mkdir -p "$OUTDIR"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --server) SERVER="$2"; shift 2 ;;
    --our-port) OUR_PORT="$2"; shift 2 ;;
    --redis-port) REDIS_PORT="$2"; shift 2 ;;
    --repeats) REPEATS="$2"; shift 2 ;;
    *) echo "unknown arg: $1" >&2; exit 2 ;;
  esac
done

[[ -n "$SERVER" ]] || { echo "--server is required" >&2; exit 2; }
command -v redis-benchmark >/dev/null || { echo "redis-benchmark not found" >&2; exit 2; }

BM="redis-benchmark -h 127.0.0.1 -t set,get -c 50 -n 1000000 -P 16 --threads 4 -r 1000000"

start_server() {
  local port=$1 srv=$2
  if [[ "$srv" != "-" ]]; then
    taskset -c 0 "$srv" --host 127.0.0.1 --port "$port" &
    SRV_PID=$!
    for i in $(seq 1 100); do
      if python3 -c "import socket; s=socket.create_connection(('127.0.0.1',$port),0.2); s.close()" 2>/dev/null; then
        return
      fi
      sleep 0.05
    done
    echo "server did not start on port $port" >&2
    exit 1
  fi
}

stop_server() {
  if [[ -n "${SRV_PID:-}" ]]; then
    kill "$SRV_PID" 2>/dev/null || true
    wait "$SRV_PID" 2>/dev/null || true
    SRV_PID=
  fi
}

# ---------------- headline config, 5 repeats, median + spread ----------------
for label in kredis redis; do
  if [[ "$label" == kredis ]]; then
    port=$OUR_PORT; srv=$SERVER
  else
    port=$REDIS_PORT; srv=-
  fi
  start_server "$port" "$srv"
  echo "== $label headline -d 256 x$REPEATS ==" | tee "$OUTDIR/headline_$label.txt"
  for r in $(seq 1 "$REPEATS"); do
    taskset -c 2-5 $BM -d 256 -p "$port" | grep "requests per second" \
      | sed "s/^/run $r: /" | tee -a "$OUTDIR/headline_$label.txt"
  done
  stop_server
done

# ---------------- value-size sweep (single run each) ----------------
for label in kredis redis; do
  if [[ "$label" == kredis ]]; then
    port=$OUR_PORT; srv=$SERVER
  else
    port=$REDIS_PORT; srv=-
  fi
  start_server "$port" "$srv"
  echo "== $label value-size sweep ==" | tee "$OUTDIR/sweep_$label.txt"
  for d in 3 256 4096; do
    echo "--- -d $d ---" | tee -a "$OUTDIR/sweep_$label.txt"
    taskset -c 2-5 $BM -d "$d" -p "$port" | grep "requests per second" \
      | tee -a "$OUTDIR/sweep_$label.txt"
  done
  stop_server
done

echo "done"
