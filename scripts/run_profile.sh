#!/usr/bin/env bash
# Profile kredis during a random-key, 256-byte SET/GET benchmark.
set -u
cd /mnt/k/Placement/projects/redis-kv
OUT=/mnt/k/Placement/projects/redis-kv/bench_results/profile.log
: > "$OUT"
pkill -9 -f kredis-server 2>/dev/null
sleep 0.5
nohup taskset -c 0 ./build-linux/kredis-server --port 6390 > /tmp/srv_profile.log 2>&1 &
sleep 1
# warm up with a short run so the table is not tiny
taskset -c 2-5 redis-benchmark -h 127.0.0.1 -p 6390 -t set,get \
  -c 50 -n 100000 -P 16 --threads 4 -r 100000 -d 256 > /dev/null 2>&1
SRV_PID=$(pgrep -f "kredis-server --port 6390" | head -1)
echo "server pid=$SRV_PID" >> "$OUT"
perf record -g -p "$SRV_PID" -- sleep 12 > /dev/null 2>> "$OUT"
taskset -c 2-5 redis-benchmark -h 127.0.0.1 -p 6390 -t set,get \
  -c 50 -n 300000 -P 16 --threads 4 -r 100000 -d 256 >> "$OUT" 2>&1
perf report -i perf.data --stdio --no-children > /mnt/k/Placement/projects/redis-kv/bench_results/perf_report.txt 2>&1
pkill -9 -f kredis-server 2>/dev/null
echo done
