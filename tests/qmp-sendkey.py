#!/usr/bin/env python3
"""Send a key combination to the local OS QEMU through QMP."""
import json
import socket
import sys

sock_path = sys.argv[1]
keys = sys.argv[2:]
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.settimeout(60)
s.connect(sock_path)
f = s.makefile("rb")


def read_message():
    while True:
        line = f.readline()
        if not line:
            raise RuntimeError("QMP connection closed")
        text = line.decode("utf-8", "replace").strip()
        if not text:
            continue
        message = json.loads(text)
        if "event" in message:
            continue
        return message


read_message()
s.sendall(b'{"execute":"qmp_capabilities"}\n')
read_message()
s.sendall(json.dumps({
    "execute": "human-monitor-command",
    "arguments": {"command-line": "sendkey " + "-".join(keys)},
}).encode() + b"\n")
print(read_message(), flush=True)
