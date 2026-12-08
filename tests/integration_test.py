#!/usr/bin/env python3
"""
Wire-level integration tests for kredis-server.

Speaks raw RESP2 over TCP (so it works everywhere, including machines without
redis-cli) and exercises: partial reads, pipelining, large values, malformed
input, abrupt disconnects, expiry, concurrency, and many simultaneous
connections. Exit code 0 means everything passed.
"""
import argparse
import os
import random
import socket
import subprocess
import sys
import threading
import time


def parse_args():
    ap = argparse.ArgumentParser()
    ap.add_argument("--server", default="build/kredis-server",
                    help="path to the kredis-server binary")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=6390)
    ap.add_argument("--iters", type=int, default=1, help="repeat fuzz rounds")
    return ap.parse_args()


def wait_port(host, port, timeout=10.0):
    end = time.time() + timeout
    while time.time() < end:
        try:
            with socket.create_connection((host, port), timeout=0.5):
                return
        except OSError:
            time.sleep(0.05)
    raise RuntimeError(f"server did not open port {port}")


class Wire:
    """Tiny RESP2 reply reader."""

    def __init__(self, host, port):
        self.sock = socket.create_connection((host, port), timeout=10)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.buf = b""

    def send(self, data):
        self.sock.sendall(data)

    def _read_line(self):
        while b"\r\n" not in self.buf:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError("connection closed by server")
            self.buf += chunk
        line, self.buf = self.buf.split(b"\r\n", 1)
        return line

    def _read_exact(self, n):
        while len(self.buf) < n:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError("connection closed by server")
            self.buf += chunk
        data, self.buf = self.buf[:n], self.buf[n:]
        return data

    def read_reply(self):
        first = self._read_line()
        if not first:
            raise EOFError("empty line")
        t = first[0:1]
        if t == b"+":
            return ("simple", first[1:].decode("utf-8", "replace"))
        if t == b"-":
            return ("error", first[1:].decode("utf-8", "replace"))
        if t == b":":
            return ("int", int(first[1:]))
        if t == b"$":
            n = int(first[1:])
            if n < 0:
                return ("null", None)
            data = self._read_exact(n)
            crlf = self._read_exact(2)
            assert crlf == b"\r\n", "bulk not CRLF-terminated"
            return ("bulk", data)
        if t == b"*":
            n = int(first[1:])
            if n < 0:
                return ("null", None)
            return ("array", [self.read_reply() for _ in range(n)])
        raise RuntimeError(f"unknown reply type byte {t!r}")

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()
        return False

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


def frame(*parts):
    out = b"*%d\r\n" % len(parts)
    for p in parts:
        pb = p if isinstance(p, bytes) else str(p).encode()
        out += b"$%d\r\n" % len(pb) + pb + b"\r\n"
    return out


def expect(w, kind, value=None):
    r = w.read_reply()
    assert r[0] == kind, f"expected {kind}, got {r!r}"
    if value is not None:
        assert r[1] == value, f"expected {value!r}, got {r[1]!r}"
    return r


def test_handshake(w):
    w.send(frame("PING"))
    expect(w, "simple", "PONG")
    w.send(frame("PING", "hello"))
    r = w.read_reply()
    assert r[0] == "bulk" and r[1] == b"hello", r


def test_basic_cmds(w):
    w.send(frame("SET", "k1", "v1"))
    expect(w, "simple", "OK")
    w.send(frame("GET", "k1"))
    expect(w, "bulk", b"v1")
    w.send(frame("GET", "nope"))
    expect(w, "null")
    w.send(frame("DEL", "k1", "nope"))
    expect(w, "int", 1)
    w.send(frame("EXISTS", "k1", "k1"))
    expect(w, "int", 0)
    w.send(frame("EXISTS", "k1"))
    expect(w, "int", 0)


def test_expiry(w):
    w.send(frame("SET", "tk", "v", "EX", "1"))
    expect(w, "simple", "OK")
    w.send(frame("TTL", "tk"))
    r = w.read_reply()
    assert r[0] == "int" and 0 <= r[1] <= 1, r
    w.send(frame("GET", "tk"))
    expect(w, "bulk", b"v")
    time.sleep(1.2)
    w.send(frame("GET", "tk"))
    expect(w, "null")
    w.send(frame("TTL", "tk"))
    expect(w, "int", -2)
    w.send(frame("SET", "pk", "v"))
    expect(w, "simple", "OK")
    w.send(frame("TTL", "pk"))
    expect(w, "int", -1)
    w.send(frame("EXPIRE", "pk", "100"))
    expect(w, "int", 1)
    w.send(frame("EXPIRE", "nope", "100"))
    expect(w, "int", 0)


def test_incr(w):
    w.send(frame("DEL", "ctr"))
    expect(w, "int", 0)
    for _ in range(5):
        w.send(frame("INCR", "ctr"))
    for _ in range(5):
        expect(w, "int", _ + 1)
    w.send(frame("DECR", "ctr"))
    expect(w, "int", 4)
    w.send(frame("SET", "bad", "abc"))
    expect(w, "simple", "OK")
    w.send(frame("INCR", "bad"))
    r = w.read_reply()
    assert r[0] == "error" and "integer" in r[1], r


def test_errors(w):
    w.send(frame("BOGUS", "a", "b"))
    r = w.read_reply()
    assert r[0] == "error" and "unknown command" in r[1], r
    w.send(frame("GET"))
    r = w.read_reply()
    assert r[0] == "error" and "wrong number of arguments" in r[1], r
    w.send(frame("SET", "a", "b", "EX", "x"))
    r = w.read_reply()
    assert r[0] == "error", r


def test_partial_reads(w):
    cmd = frame("SET", "partial", "value-xyz")
    for i in range(len(cmd)):
        w.send(cmd[i:i + 1])
    expect(w, "simple", "OK")
    w.send(frame("GET", "partial"))
    expect(w, "bulk", b"value-xyz")


def test_pipelining(w):
    n = 300
    w.send(b"".join(frame("INCR", "pipe") for _ in range(n)))
    for i in range(n):
        expect(w, "int", i + 1)


def test_large_value(w):
    blob = os.urandom(4 * 1024 * 1024)
    w.send(frame("SET", "big", blob))
    expect(w, "simple", "OK")
    w.send(frame("GET", "big"))
    r = w.read_reply()
    assert r[0] == "bulk" and r[1] == blob, "big value mismatch"


def test_malformed(w):
    # Invalid bulk length: errors immediately, all bytes present.
    w.send(b"*1\r\n$abc\r\n")
    r = w.read_reply()
    assert r[0] == "error", r
    # Server must close after protocol error; try to read -> EOF.
    eof = False
    try:
        w.read_reply()
    except EOFError:
        eof = True
    assert eof, "expected connection close after protocol error"


def test_garbage_does_not_kill_server(host, port, iters):
    for _ in range(iters):
        sock = socket.create_connection((host, port), timeout=5)
        sock.sendall(bytes(random.Random().randbytes(random.randint(1, 512))))
        # sometimes slam it shut mid-write
        if random.random() < 0.5:
            sock.close()
        else:
            sock.settimeout(0.3)
            try:
                sock.recv(4096)
            except (socket.timeout, OSError):
                pass
            sock.close()


def test_concurrency(host, port):
    errs = []

    def worker(tid):
        try:
            w = Wire(host, port)
            for i in range(50):
                w.send(frame("SET", f"ck:{tid}:{i}", str(i)))
                expect(w, "simple", "OK")
                w.send(frame("GET", f"ck:{tid}:{i}"))
                expect(w, "bulk", str(i).encode())
            w.close()
        except Exception as e:  # noqa: BLE001
            errs.append(e)

    threads = [threading.Thread(target=worker, args=(t,)) for t in range(16)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert not errs, f"concurrency errors: {errs[:3]}"


def test_many_connections(host, port):
    conns = []
    for _ in range(300):
        conns.append(Wire(host, port))
    for w in conns:
        w.send(frame("PING"))
    for w in conns:
        expect(w, "simple", "PONG")
    for w in conns:
        w.close()


def test_info(w):
    w.send(frame("INFO"))
    r = w.read_reply()
    assert r[0] == "bulk", r
    text = r[1].decode()
    for needle in ("redis_version", "connected_clients", "total_commands_processed",
                   "used_memory", "db0"):
        assert needle in text, f"INFO missing {needle}"


def main():
    args = parse_args()
    if not os.path.exists(args.server):
        sys.exit(f"server binary not found: {args.server}")

    server = subprocess.Popen(
        [args.server, "--host", args.host, "--port", str(args.port)],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    try:
        wait_port(args.host, args.port)

        with Wire(args.host, args.port) as w:
            test_handshake(w)
            test_basic_cmds(w)
            test_expiry(w)
            test_incr(w)
            test_errors(w)
            test_partial_reads(w)
            test_pipelining(w)
            test_large_value(w)
            test_info(w)
            test_malformed(w)  # must be last on this connection

        test_garbage_does_not_kill_server(args.host, args.port, args.iters)
        test_concurrency(args.host, args.port)
        test_many_connections(args.host, args.port)
        print("integration tests passed")
    finally:
        server.terminate()
        try:
            server.wait(timeout=5)
        except subprocess.TimeoutExpired:
            server.kill()


if __name__ == "__main__":
    main()
