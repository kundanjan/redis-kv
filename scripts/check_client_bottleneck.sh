#!/usr/bin/env bash
set -u
cd /mnt/k/Placement/projects/redis-kv
bash scripts/start_server.sh 6390 > /dev/null 2>&1
echo "--- client CPU + server CPU during load (5 samples) ---"
taskset -c 2-5 redis-benchmark -h 127.0.0.1 -p 6390 -q \
  -t set,get -c 50 -n 2000000 -P 16 --threads 4 -r 200000 -d 256 \
  > /dev/null 2>&1 &
B=$!
for i in 1 2 3 4 5; do
  sleep 1
  ps -eo pid,pcpu,comm | grep -E "redis-benchmark|kredis-server" | grep -v grep | awk '{print $1, $2"%"}'
done
wait $B
echo "--- done ---"
pkill -9 -f 'kredis-server --port' 2>/dev/null
