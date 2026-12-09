#!/usr/bin/env bash
# Denser profile: higher frequency, longer benchmark, plus SET-only to focus
# on the hot write path.
set -u
cd /mnt/k/Placement/projects/redis-kv
OUT=/mnt/k/Placement/projects/redis-kv/bench_results/profile2.log
: > "$OUT"
pkill -9 -f kredis-server 2>/dev/null
sleep 0.5
nohup taskset -c 0 ./build-linux/kredis-server --port 6390 > /tmp/srv_profile2.log 2>&1 &
sleep 1
taskset -c 2-5 redis-benchmark -h 127.0.0.1 -p 6390 -t set,get \
  -c 50 -n 100000 -P 16 --threads 4 -r 100000 -d 256 > /dev/null 2>&1
SRV_PID=$(pgrep -f "kredis-server --port 6390" | head -1)
echo "server pid=$SRV_PID" >> "$OUT"
perf record -F 999 -g -p "$SRV_PID" -- sleep 20 > /dev/null 2>> "$OUT"
taskset -c 2-5 redis-benchmark -h 127.0.0.1 -p 6390 -t set,get \
  -c 50 -n 300000 -P 16 --threads 4 -r 100000 -d 256 >> "$OUT" 2>&1
perf report -i perf.data --stdio --no-children > bench_results/perf2_report.txt 2>&1
pkill -9 -f kredis-server 2>/dev/null
echo done
