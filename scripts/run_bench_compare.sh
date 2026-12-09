#!/usr/bin/env bash
# Run the identical memory-bounded, random-key benchmark against kredis and
# real Redis. Usage: bash scripts/run_bench_compare.sh
set -u
cd /mnt/k/Placement/projects/redis-kv
OUT=/mnt/k/Placement/projects/redis-kv/bench_results/compare_random.log
: > "$OUT"

bench() {  # $1=label $2=port $3=server-or-
  local label=$1 port=$2 srv=$3
  if [[ "$srv" != "-" ]]; then
    pkill -9 -f kredis-server 2>/dev/null
    sleep 0.5
    nohup "$srv" --port "$port" > /tmp/srv_${label}.log 2>&1 &
    sleep 1
    python3 - "$port" <<'PY' || { echo "$label: server failed to start" >> "$OUT"; return 1; }
import socket, time, sys
for _ in range(50):
    try:
        s=socket.create_connection(("127.0.0.1", int(sys.argv[1])),0.2); s.close(); break
    except OSError:
        time.sleep(0.1)
else:
    raise SystemExit(1)
PY
  fi
  echo "== $label ==" >> "$OUT"
  taskset -c 0 redis-benchmark -h 127.0.0.1 -p "$port" -t set,get \
    -c 50 -n 200000 -P 16 --threads 4 -r 200000 -d 4096 >> "$OUT" 2>&1
  echo "bench_rc=$? ($label)" >> "$OUT"
  if [[ "$srv" != "-" ]]; then
    if pgrep -f kredis-server > /dev/null; then echo "server: ALIVE" >> "$OUT"; else echo "server: DEAD" >> "$OUT"; fi
    pkill -9 -f kredis-server 2>/dev/null
  fi
}

bench kredis 6390 /mnt/k/Placement/projects/redis-kv/build-linux/kredis-server
bench redis 6379 -
echo done
