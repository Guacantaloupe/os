#!/usr/bin/env python3
"""Send a QMP screendump command to the local OS QEMU socket."""
import json
import socket
import sys

sock_path = sys.argv[1]
out_path = sys.argv[2]
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.settimeout(150)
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
        print(text, flush=True)
        if "event" in message:
            continue
        return message


read_message()
s.sendall(b'{"execute":"qmp_capabilities"}\n')
print(read_message(), flush=True)
s.sendall(json.dumps({
    "execute": "screendump",
    "arguments": {"filename": out_path},
}).encode() + b"\n")
print(read_message(), flush=True)
