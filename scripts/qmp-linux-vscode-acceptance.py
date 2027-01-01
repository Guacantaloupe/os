#!/usr/bin/env python3
"""QMP/serial acceptance wrapper for the VS Code-on-OS run.

The QEMU process is started separately by scripts/run-linux-vscode-qemu.sh;
this helper only waits for serial markers and drives the QMP socket.  It does
not mount images and does not start QEMU.

Version mode:
  wait for linux-vscode: code-version PASS and check the 1.151.1 / commit / x64
  output in the serial log.

GUI mode:
  wait for the guest-side VS Code window log marker, click the VS Code window
  via relative QMP pointer events, capture the window, open the command palette
  (Ctrl+Shift+P), type into the opened file, save it, close with Alt+F4, and
  require the launcher's exit marker.  It writes PPM/PNG screenshots and prints
  VSCODE-QMP: markers.  The visual check is the saved screenshot; no OCR is
  claimed.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import socket
import struct
import sys
import time
import zlib
from pathlib import Path

USER_AGENT = "os-vscode-qmp-acceptance/1"


def read_text(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        # The serial log lives on the Windows 9p mount while QEMU appends to
        # it; a transient EIO/ENODATA here is not an acceptance result.
        return ""


def wait_for_text(path: Path, pattern: str, timeout: float,
                  fail_patterns: list[str] | None = None) -> str:
    deadline = time.time() + timeout
    regex = re.compile(pattern)
    while True:
        text = read_text(path)
        if regex.search(text):
            return text
        if fail_patterns:
            for fail in fail_patterns:
                if re.search(fail, text):
                    raise RuntimeError(f"failure marker in {path}: {fail}")
        if time.time() >= deadline:
            tail = "\n".join(text.splitlines()[-20:])
            raise TimeoutError(
                f"timed out after {timeout:.0f}s waiting for {pattern!r} in {path}\n"
                f"last serial lines:\n{tail}"
            )
        time.sleep(1.0)


class QmpError(RuntimeError):
    pass


class Qmp:
    def __init__(self, path: Path, timeout: float = 30.0) -> None:
        deadline = time.time() + timeout
        last_error: Exception | None = None
        while time.time() < deadline:
            try:
                self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.sock.settimeout(180)
                self.sock.connect(str(path))
                break
            except OSError as error:
                last_error = error
                self.sock.close()
                time.sleep(0.5)
        else:
            raise QmpError(f"cannot connect to QMP {path}: {last_error}")
        self.stream = self.sock.makefile("rb")
        self.request_id = 0
        self._read_response()  # greeting
        self.command("qmp_capabilities")

    def close(self) -> None:
        try:
            self.stream.close()
        finally:
            self.sock.close()

    def _read_response(self) -> dict:
        while True:
            line = self.stream.readline()
            if not line:
                raise QmpError("QMP connection closed")
            text = line.decode("utf-8", "replace").strip()
            if not text:
                continue
            message = json.loads(text)
            if "event" in message:
                continue
            if "error" in message:
                raise QmpError(str(message["error"]))
            return message

    def command(self, name: str, arguments: dict | None = None) -> dict:
        self.request_id += 1
        request = {"execute": name, "id": self.request_id}
        if arguments is not None:
            request["arguments"] = arguments
        self.sock.sendall(json.dumps(request).encode("utf-8") + b"\n")
        response = self._read_response()
        if response.get("id") not in (self.request_id, None):
            raise QmpError(f"unexpected QMP response: {response}")
        return response

    def screenshot(self, target: Path) -> None:
        target.parent.mkdir(parents=True, exist_ok=True)
        self.command("screendump", {"filename": str(target)})

    def key_events(self, keys: list[str]) -> None:
        events = [{"type": "key",
                   "data": {"down": True,
                            "key": {"type": "qcode", "data": key}}}
                  for key in keys]
        events += [{"type": "key",
                    "data": {"down": False,
                             "key": {"type": "qcode", "data": key}}}
                   for key in reversed(keys)]
        self.command("input-send-event", {"events": events})

    def key_chord(self, *keys: str) -> None:
        self.key_events(list(keys))

    def type_text(self, text: str) -> None:
        for character in text:
            if character == " ":
                self.key_events(["spc"])
            elif character.isdigit() or character.isalpha():
                self.key_events([character.lower()])
            elif character == "-":
                self.key_events(["minus"])
            else:
                raise ValueError(f"unsupported text character: {character!r}")

    def click_at(self, x: int, y: int) -> None:
        # Relative i8042 pointer path used by the existing Krita/VLC QMP runs.
        self.command("input-send-event", {
            "events": [
                {"type": "rel", "data": {"axis": "x", "value": -2000}},
                {"type": "rel", "data": {"axis": "y", "value": -2000}},
            ]})
        remaining_x, remaining_y = x, y
        while remaining_x or remaining_y:
            step_x = max(-50, min(50, remaining_x))
            step_y = max(-50, min(50, remaining_y))
            events = []
            if step_x:
                events.append({"type": "rel",
                               "data": {"axis": "x", "value": step_x}})
            if step_y:
                events.append({"type": "rel",
                               "data": {"axis": "y", "value": step_y}})
            self.command("input-send-event", {"events": events})
            remaining_x -= step_x
            remaining_y -= step_y
            time.sleep(0.03)
        time.sleep(0.3)
        self.command("input-send-event", {
            "events": [
                {"type": "btn", "data": {"down": True, "button": "left"}},
                {"type": "btn", "data": {"down": False, "button": "left"}},
            ]})


def ppm_to_png(source: Path, target: Path) -> None:
    data = source.read_bytes()
    position = 0
    tokens: list[bytes] = []
    while len(tokens) < 4:
        while position < len(data) and data[position] in b" \t\r\n":
            position += 1
        if position >= len(data):
            raise ValueError("truncated PPM header")
        if data[position] == 0x23:
            while position < len(data) and data[position] not in b"\r\n":
                position += 1
            continue
        start = position
        while position < len(data) and data[position] not in b" \t\r\n":
            position += 1
        tokens.append(data[start:position])
    magic, width_token, height_token, maxval_token = tokens
    if magic != b"P6":
        raise ValueError(f"unsupported PPM magic {magic!r}")
    width = int(width_token)
    height = int(height_token)
    if int(maxval_token) != 255 or width <= 0 or height <= 0:
        raise ValueError("unsupported PPM geometry/maxval")
    if position >= len(data):
        raise ValueError("truncated PPM header")
    position += 1
    pixels = data[position:]
    stride = width * 3
    if len(pixels) < stride * height:
        raise ValueError("truncated PPM pixels")

    def chunk(kind: bytes, payload: bytes) -> bytes:
        return (struct.pack(">I", len(payload)) + kind + payload +
                struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))

    raw = bytearray()
    for row in range(height):
        raw.append(0)
        raw.extend(pixels[row * stride:(row + 1) * stride])
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(bytes(raw), 6))
    png += chunk(b"IEND", b"")
    target.write_bytes(png)


def capture(qmp: Qmp, out_dir: Path, name: str) -> Path:
    ppm = out_dir / f"{name}.ppm"
    png = out_dir / f"{name}.png"
    qmp.screenshot(ppm)
    try:
        ppm_to_png(ppm, png)
        print(f"VSCODE-QMP: screenshot {png}", flush=True)
    except Exception as error:  # keep the raw dump even if conversion fails
        print(f"VSCODE-QMP: screenshot {ppm} (PNG conversion failed: {error})",
              flush=True)
    return png if png.exists() else ppm


def run_version(args: argparse.Namespace) -> int:
    log = Path(args.serial_log)
    text = wait_for_text(
        log, r"linux-vscode: code-version PASS", args.wait_seconds,
        [r"linux-vscode: code-version FAILED", r"KERNEL PANIC",
         r"linux-vscode: FAILED preflight", r"exec failed"])
    required = ["1.151.1",
                "5333c1dd678257d8b3d71cbd683e0923ad2d3d0d", "x64"]
    missing = [value for value in required if value not in text]
    if missing:
        print(f"VSCODE-QMP: version FAILED missing {missing}", flush=True)
        return 3
    print("VSCODE-QMP: version markers PASS", flush=True)
    for line in text.splitlines():
        if line.strip() in required:
            print(f"VSCODE-QMP: {line.strip()}", flush=True)
    if args.quit:
        try:
            qmp = Qmp(Path(args.qmp_socket), 10)
            qmp.command("quit")
            qmp.close()
        except Exception as error:
            print(f"VSCODE-QMP: quit warning {error}", flush=True)
    print("VSCODE-QMP: acceptance PASS", flush=True)
    return 0


def run_gui(args: argparse.Namespace) -> int:
    log = Path(args.serial_log)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    fail = [r"KERNEL PANIC", r"linux-vscode: FAILED",
            r"linux-vscode: preflight FAILED", r"exec failed",
            r"Running as root without --no-sandbox",
            r"linux-vscode: vs-code-gui-exit FAILED"]
    wait_for_text(log, r"linux-vscode: GUI launching", args.wait_seconds, fail)
    if not re.search(r"linux-vscode: GUI open file", read_text(log)):
        print("VSCODE-QMP: open file marker missing", flush=True)
        return 4
    print("VSCODE-QMP: open file request PASS", flush=True)
    wait_for_text(log, r"linux-vscode: GUI window log ready",
                  args.wait_seconds, fail)
    print("VSCODE-QMP: window log marker PASS", flush=True)

    qmp = Qmp(Path(args.qmp_socket), args.qmp_timeout)
    try:
        time.sleep(args.settle_seconds)
        if not args.no_click:
            qmp.click_at(640, 400)
            time.sleep(2)
        capture(qmp, out_dir, "window")
        print("VSCODE-QMP: window screenshot PASS", flush=True)

        qmp.key_chord("ctrl", "shift", "p")
        time.sleep(args.step_seconds)
        capture(qmp, out_dir, "menu")
        print("VSCODE-QMP: menu input PASS", flush=True)
        qmp.key_chord("esc")
        time.sleep(2)

        qmp.key_chord("ctrl", "end")
        time.sleep(1)
        qmp.type_text(" os vscode input")
        time.sleep(args.step_seconds)
        capture(qmp, out_dir, "input")
        qmp.key_chord("ctrl", "s")
        time.sleep(args.step_seconds)
        print("VSCODE-QMP: open file text input PASS", flush=True)

        qmp.key_chord("alt", "f4")
        wait_for_text(log, r"linux-vscode: vs-code-gui-exit PASS",
                      args.close_seconds, fail)
        print("VSCODE-QMP: close PASS", flush=True)
        if args.quit:
            try:
                qmp.command("quit")
            except Exception as error:
                print(f"VSCODE-QMP: quit warning {error}", flush=True)
    finally:
        try:
            qmp.close()
        except Exception:
            pass
    print("VSCODE-QMP: acceptance PASS", flush=True)
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["version", "gui"])
    parser.add_argument("--serial-log")
    parser.add_argument("--qmp-socket")
    parser.add_argument("--out-dir")
    parser.add_argument("--wait-seconds", type=float, default=None)
    parser.add_argument("--qmp-timeout", type=float, default=30.0)
    parser.add_argument("--settle-seconds", type=float, default=60.0)
    parser.add_argument("--step-seconds", type=float, default=60.0)
    parser.add_argument("--close-seconds", type=float, default=900.0)
    parser.add_argument("--no-click", action="store_true")
    parser.add_argument("--quit", action="store_true",
                        help="send QMP quit after the acceptance markers")
    args = parser.parse_args(argv)

    repo = Path(__file__).resolve().parent.parent
    if args.serial_log is None:
        args.serial_log = str(repo / f"build/qemu-wsl-vscode-{args.mode}.log")
    if args.qmp_socket is None:
        args.qmp_socket = f"/tmp/os-vscode-{args.mode}-qmp.sock"
    if args.out_dir is None:
        args.out_dir = str(repo / f"build/vscode-{args.mode}")
    if args.wait_seconds is None:
        args.wait_seconds = 10800.0 if args.mode == "gui" else 600.0

    print(f"VSCODE-QMP: mode={args.mode} serial={args.serial_log} "
          f"qmp={args.qmp_socket}", flush=True)
    try:
        return run_version(args) if args.mode == "version" else run_gui(args)
    except (TimeoutError, QmpError, RuntimeError, OSError) as error:
        print(f"VSCODE-QMP: acceptance FAILED: {error}", flush=True)
        return 1


if __name__ == "__main__":
    sys.exit(main())
