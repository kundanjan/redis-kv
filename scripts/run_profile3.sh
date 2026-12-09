#!/usr/bin/env bash
# Cycles-based profile (dense) of the SET path under load.
set -u
cd /mnt/k/Placement/projects/redis-kv
OUT=/mnt/k/Placement/projects/redis-kv/bench_results/profile3.log
: > "$OUT"
pkill -9 -f kredis-server 2>/dev/null
sleep 0.5
nohup taskset -c 0 ./build-linux/kredis-server --port 6390 > /tmp/srv_profile3.log 2>&1 &
sleep 1
# preload ~200k keys so we profile steady-state inserts/churn
redis-benchmark -h 127.0.0.1 -p 6390 -t set \
  -c 50 -n 200000 -P 16 --threads 4 -r 200000 -d 256 > /dev/null 2>&1
SRV_PID=$(pgrep -f "kredis-server --port 6390" | head -1)
echo "server pid=$SRV_PID" >> "$OUT"
perf record -F 2000 -e cycles -g -p "$SRV_PID" -- sleep 15 > /dev/null 2>> "$OUT"
taskset -c 2-5 redis-benchmark -h 127.0.0.1 -p 6390 -t set,get \
  -c 50 -n 300000 -P 16 --threads 4 -r 200000 -d 256 >> "$OUT" 2>&1
perf report -i perf.data --stdio --no-children > bench_results/perf3_report.txt 2>&1
pkill -9 -f kredis-server 2>/dev/null
echo done
