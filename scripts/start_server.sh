#!/usr/bin/env bash
# Start kredis detached on a port. Usage: bash scripts/start_server.sh [port]
set -u
PORT=${1:-6390}
pkill -9 -f 'kredis-server --port' 2>/dev/null
sleep 0.5
nohup taskset -c 0 /mnt/k/Placement/projects/redis-kv/build-linux/kredis-server --port "$PORT" \
  > /tmp/srv_${PORT}.log 2>&1 &
sleep 1
python3 - "$PORT" <<'PY' || { echo "server failed to start"; exit 1; }
import socket, time, sys
for _ in range(50):
    try:
        s=socket.create_connection(("127.0.0.1", int(sys.argv[1])),0.2); s.close(); break
    except OSError:
        time.sleep(0.1)
else:
    raise SystemExit(1)
PY
echo "server up on $PORT (pid $(pgrep -f 'kredis-server --port' | head -1))"
