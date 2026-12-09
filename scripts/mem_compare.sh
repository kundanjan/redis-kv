#!/usr/bin/env bash
# Load 1M keys into both servers, compare RSS and INFO memory.
set -u
cd /mnt/k/Placement/projects/redis-kv
OUT=bench_results/mem_compare.txt
: > "$OUT"

bash scripts/start_server.sh 6390 > /dev/null 2>&1

echo "== loading 1M keys (d=32) into kredis ==" | tee -a "$OUT"
redis-benchmark -h 127.0.0.1 -p 6390 -q -t set -c 50 -n 1000000 \
  -P 16 --threads 4 -r 1000000 -d 32 > /dev/null 2>&1
KR_PID=$(pgrep -f 'kredis-server --port 6390' | head -1)
KR_RSS=$(ps -o rss= -p "$KR_PID" | tr -d ' ')
echo "kredis RSS: $((KR_RSS/1024)) MB" | tee -a "$OUT"
redis-cli -p 6390 info memory | grep -E "used_memory:" | tee -a "$OUT"
pkill -9 -f 'kredis-server --port' 2>/dev/null
sleep 0.5

echo "== loading 1M keys (d=32) into redis ==" | tee -a "$OUT"
redis-cli -p 6379 flushall > /dev/null
redis-benchmark -h 127.0.0.1 -p 6379 -q -t set -c 50 -n 1000000 \
  -P 16 --threads 4 -r 1000000 -d 32 > /dev/null 2>&1
RD_PID=$(pgrep -f 'redis-server 127.0.0.1:6379' | head -1)
RD_RSS=$(ps -o rss= -p "$RD_PID" | tr -d ' ')
echo "redis RSS: $((RD_RSS/1024)) MB" | tee -a "$OUT"
redis-cli -p 6379 info memory | grep -E "used_memory:" | tee -a "$OUT"
redis-cli -p 6379 flushall > /dev/null

echo "=== memory comparison (1M keys, d=32) ===" | tee -a "$OUT"
python3 - "$OUT" <<'PY'
import sys
for l in open(sys.argv[1]):
    if "RSS" in l or "used_memory" in l:
        print(l.strip())
PY
