#!/usr/bin/env bash
# 5 repeats per config, median + spread. Usage:
#   bash scripts/bench_median.sh --server ./build/kredis-server [--redis-port 6379]
set -u
cd /mnt/k/Placement/projects/redis-kv
SERVER=
REDIS_PORT=6379
OUR_PORT=6390
REPEATS=5
OUTDIR=bench_results/median
mkdir -p "$OUTDIR"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --server) SERVER="$2"; shift 2 ;;
    --redis-port) REDIS_PORT="$2"; shift 2 ;;
    --our-port) OUR_PORT="$2"; shift 2 ;;
    --repeats) REPEATS="$2"; shift 2 ;;
    *) echo "unknown arg: $1" >&2; exit 2 ;;
  esac
done

[[ -n "$SERVER" ]] || { echo "--server is required" >&2; exit 2; }

run_one() {  # $1=port $2=label $3=d $4=tag
  local port=$1 label=$2 d=$3 tag=$4
  taskset -c 2-5 redis-benchmark -h 127.0.0.1 -p "$port" -q \
    -t set,get -c 50 -n 300000 -P 16 --threads 4 -r 300000 -d "$d" \
    2>/dev/null | grep -E "^(SET|GET)" | sed -E "s/^([A-Z]+):.*rps=([0-9.]+).*/\1 \2/" \
    | while read -r cmd rps; do echo "$tag $label $cmd $d $rps"; done
}

start_srv() {
  pkill -9 -f kredis-server 2>/dev/null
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

for d in 3 256 4096; do
  for label in kredis redis; do
    if [[ "$label" == kredis ]]; then
      start_srv
      port=$OUR_PORT
    else
      port=$REDIS_PORT
    fi
    echo "== $label d=$d ==" > "$OUTDIR/${label}_d${d}.txt"
    for r in $(seq 1 "$REPEATS"); do
      run_one "$port" "$label" "$d" "run$r" >> "$OUTDIR/${label}_d${d}.txt"
    done
    if [[ "$label" == kredis ]]; then pkill -9 -f kredis-server 2>/dev/null; fi
    # print medians
    python3 - "$OUTDIR/${label}_d${d}.txt" "$label" "$d" <<'PY'
import sys, statistics
fn, label, d = sys.argv[1], sys.argv[2], sys.argv[3]
cmd2 = {"SET": [], "GET": []}
for line in open(fn):
    parts = line.split()
    if len(parts) == 5 and parts[2] in cmd2:
        cmd2[parts[2]].append(float(parts[4]))
for cmd, vals in cmd2.items():
    if vals:
        vals.sort()
        med = statistics.median(vals)
        print(f"{label} {cmd} d={d}: median={med:.0f} min={vals[0]:.0f} max={vals[-1]:.0f} spread={vals[-1]-vals[0]:.0f}")
PY
  done
done
echo done
