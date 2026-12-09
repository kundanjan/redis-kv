#!/usr/bin/env bash
# One config pair (kredis vs redis) for one value size, 5 repeats each.
# Usage: bash scripts/bench_median_one.sh --server PATH --size 256 [--repeats 5]
set -u
cd /mnt/k/Placement/projects/redis-kv
SERVER=
SIZE=256
REPEATS=5
REDIS_PORT=6379
OUR_PORT=6390

while [[ $# -gt 0 ]]; do
  case "$1" in
    --server) SERVER="$2"; shift 2 ;;
    --size) SIZE="$2"; shift 2 ;;
    --repeats) REPEATS="$2"; shift 2 ;;
    *) echo "unknown arg: $1" >&2; exit 2 ;;
  esac
done
[[ -n "$SERVER" ]] || { echo "--server required" >&2; exit 2; }

OUTDIR=bench_results/median
mkdir -p "$OUTDIR"
RESULT="$OUTDIR/size_${SIZE}.txt"
: > "$RESULT"

start_srv() {
  # Careful: "kredis-server" alone would match this script's own command line
  # (it contains the server path), so match the running server's full cmdline.
  pkill -9 -f 'kredis-server --port' 2>/dev/null
  sleep 0.5
  nohup taskset -c 0 "$SERVER" --port "$OUR_PORT" > /tmp/srv_median.log 2>&1 &
  sleep 1
  python3 - "$OUR_PORT" <<'PY' || { echo "server failed to start" >&2; exit 1; }
import socket, time, sys
for _ in range(50):
    try:
        s=socket.create_connection(("127.0.0.1", int(sys.argv[1])),0.2); s.close(); break
    except OSError:
        time.sleep(0.1)
else:
    raise SystemExit(1)
PY
}

run_one() {  # $1=port $2=label $3=runid
  redis-benchmark -h 127.0.0.1 -p "$1" -q \
    -t set,get -c 50 -n 300000 -P 16 --threads 4 -r 300000 -d "$SIZE" \
    2>/dev/null | tr -d '\r' | grep -E "(SET|GET): [0-9.]+ requests per second" \
    | sed -E "s/.*(SET|GET): ([0-9.]+) requests per second.*/\1 \2/" \
    | while read -r cmd rps; do echo "$3 $2 $cmd $SIZE $rps"; done
}

preload() {  # $1=port
  redis-benchmark -h 127.0.0.1 -p "$1" -q \
    -t set -c 50 -n 300000 -P 16 --threads 4 -r 300000 -d "$SIZE" \
    > /dev/null 2>&1
}

for label in kredis redis; do
  [[ "$label" == kredis ]] && { start_srv; port=$OUR_PORT; } || port=$REDIS_PORT
  preload "$port"   # steady-state keyspace so runs are comparable
  for r in $(seq 1 "$REPEATS"); do
    run_one "$port" "$label" "run$r" >> "$RESULT"
  done
  [[ "$label" == kredis ]] && pkill -9 -f 'kredis-server --port' 2>/dev/null
done

python3 - "$RESULT" <<'PY'
import sys, statistics
fn = sys.argv[1]
data = {}  # (label, cmd) -> [rps]
for line in open(fn):
    parts = line.split()
    if len(parts) == 5 and parts[2] in ("SET", "GET"):
        data.setdefault((parts[1], parts[2]), []).append(float(parts[4]))
for (label, cmd), vals in sorted(data.items()):
    vals.sort()
    print(f"{label} {cmd}: median={statistics.median(vals):.0f} min={vals[0]:.0f} max={vals[-1]:.0f} spread={vals[-1]-vals[0]:.0f}")
PY
echo done
