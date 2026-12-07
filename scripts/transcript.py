#!/usr/bin/env python3
"""
Run a fixed command transcript against any RESP2 server and print canonical
normalized replies. Used by compare_with_redis.sh to diff kredis-server against
real Redis behavior. Time-dependent values (TTL) are normalized so the outputs
can be compared directly.
"""
import argparse
import socket
import sys
import time

COMMANDS = [
    ("PING",),
    ("PING", "hello"),
    ("ECHO", "echo-this"),
    ("SET", "k", "v"),
    ("GET", "k"),
    ("GET", "missing"),
    ("SET", "k", "v2", "EX", "100"),
    ("TTL", "k"),
    ("SET", "pk", "pv"),
    ("TTL", "pk"),
    ("TTL", "missing"),
    ("EXPIRE", "pk", "50"),
    ("TTL", "pk"),
    ("EXPIRE", "missing", "10"),
    ("SET", "n", "5"),
    ("INCR", "n"),
    ("INCR", "n"),
    ("DECR", "n"),
    ("SET", "nonint", "abc"),
    ("INCR", "nonint"),
    ("SET", "big", "x" * 1000),
    ("STRLEN", "big"),          # unsupported -> unknown command error
    ("GET", "big"),
    ("DEL", "k", "pk", "missing"),
    ("EXISTS", "k", "pk"),
    ("DBSIZE",),
    ("INFO",),
    ("FLUSHALL",),
    ("DBSIZE",),
    ("COMMAND",),
    ("CONFIG", "GET", "maxmemory"),
    ("CLIENT", "SETINFO", "lib-name", "transcript"),
    ("QUIT",),
]


def connect(host, port):
    s = socket.create_connection((host, port), timeout=5)
    s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    return s


def read_line(buf, s):
    while b"\r\n" not in buf:
        chunk = s.recv(65536)
        if not chunk:
            raise EOFError
        buf += chunk
    line, buf = buf.split(b"\r\n", 1)
    return line, buf


def read_exact(buf, s, n):
    while len(buf) < n:
        chunk = s.recv(65536)
        if not chunk:
            raise EOFError
        buf += chunk
    data, buf = buf[:n], buf[n:]
    return data, buf


def read_reply(s, buf=b""):
    first, buf = read_line(buf, s)
    t = first[0:1]
    if t in (b"+", b"-"):
        return first[1:].decode("utf-8", "replace"), buf
    if t == b":":
        return int(first[1:]), buf
    if t == b"$":
        n = int(first[1:])
        if n < 0:
            return "<null>", buf
        data, buf = read_exact(buf, s, n)
        _, buf = read_exact(buf, s, 2)
        return data.decode("utf-8", "replace"), buf
    if t == b"*":
        n = int(first[1:])
        if n < 0:
            return "<null>", buf
        items = []
        for _ in range(n):
            item, buf = read_reply(s, buf)
            items.append(item)
        return items, buf
    return f"<unparsed:{first!r}>", buf


def normalize(reply, cmd):
    # TTL values are wall-clock dependent -> bucket them.
    if cmd[0].upper() == "TTL" and isinstance(reply, int):
        if reply == -1:
            return "TTL:-1"
        if reply == -2:
            return "TTL:-2"
        return "TTL:positive"
    if len(cmd) > 1 and cmd[0].upper() == "TTL":
        return reply
    # INFO content is server-specific by design; only the reply type matters.
    if cmd[0].upper() == "INFO":
        return "INFO:<bulk>"
    return reply


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=6379)
    args = ap.parse_args()

    s = connect(args.host, args.port)
    try:
        buf = b""
        for cmd in COMMANDS:
            parts = [p.encode() for p in cmd]
            n = len(parts)
            s.sendall(b"*%d\r\n" % n + b"".join(
                b"$%d\r\n" % len(p) + p + b"\r\n" for p in parts))
            reply, buf = read_reply(s, buf)
            print(f"{' '.join(cmd)} => {normalize(reply, cmd)!r}")
    finally:
        try:
            s.close()
        except OSError:
            pass


if __name__ == "__main__":
    main()
