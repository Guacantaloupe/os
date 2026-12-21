#!/usr/bin/env python3
"""Verify a complete IPv4 DHCP exchange in an Ethernet PCAP capture."""

import argparse
import ipaddress
import struct
import sys


def dhcp_message(frame):
    if len(frame) < 14:
        return None
    ether_type = int.from_bytes(frame[12:14], "big")
    offset = 14
    for _ in range(2):
        if ether_type not in (0x8100, 0x88A8):
            break
        if len(frame) < offset + 4:
            return None
        ether_type = int.from_bytes(frame[offset + 2:offset + 4], "big")
        offset += 4
    if ether_type != 0x0800 or len(frame) < offset + 20:
        return None
    ip = frame[offset:]
    ihl = (ip[0] & 15) * 4
    total = int.from_bytes(ip[2:4], "big")
    if (ip[0] >> 4 != 4 or ihl < 20 or total < ihl + 8 or
            total > len(ip) or ip[9] != 17 or
            int.from_bytes(ip[6:8], "big") & 0x3FFF):
        return None
    udp = ip[ihl:total]
    src, dst, size = struct.unpack_from("!HHH", udp)
    if (src, dst) not in ((68, 67), (67, 68)) or size < 248 or size > len(udp):
        return None
    bootp = udp[8:size]
    if (bootp[0] != (1 if src == 68 else 2) or bootp[1:3] != b"\x01\x06" or
            bootp[236:240] != b"\x63\x82\x53\x63"):
        return None
    options = {}
    pos = 240
    while pos < len(bootp):
        code = bootp[pos]
        pos += 1
        if code == 255:
            break
        if code == 0:
            continue
        if pos >= len(bootp):
            return None
        length = bootp[pos]
        pos += 1
        if pos + length > len(bootp) or code in options:
            return None
        options[code] = bootp[pos:pos + length]
        pos += length
    kind = options.get(53)
    if kind not in (b"\x01", b"\x02", b"\x03", b"\x05"):
        return None
    if (kind[0] in (1, 3)) != (src == 68):
        return None
    return (kind[0], (bootp[4:8], bootp[28:34]), bootp[16:20], options)


def pcap_frames(stream):
    header = stream.read(24)
    if len(header) != 24:
        raise ValueError("incomplete PCAP header")
    endian = {b"\xd4\xc3\xb2\xa1": "<", b"\x4d\x3c\xb2\xa1": "<",
              b"\xa1\xb2\xc3\xd4": ">", b"\xa1\xb2\x3c\x4d": ">"}.get(header[:4])
    if not endian:
        raise ValueError("unsupported PCAP format")
    major, minor, _, _, snaplen, linktype = struct.unpack(endian + "HHIIII", header[4:])
    if (major, minor) != (2, 4) or linktype != 1 or not snaplen:
        raise ValueError("expected Ethernet PCAP version 2.4")
    while True:
        record = stream.read(16)
        if not record:
            return
        if len(record) != 16:
            raise ValueError("incomplete PCAP record")
        _, _, captured, original = struct.unpack(endian + "IIII", record)
        if captured > snaplen or captured > original or captured > 65535:
            raise ValueError("invalid PCAP record size")
        frame = stream.read(captured)
        if len(frame) != captured:
            raise ValueError("incomplete PCAP frame")
        yield frame


def find_lease(frames):
    transactions = {}
    for frame in frames:
        message = dhcp_message(frame)
        if not message:
            continue
        kind, key, address, options = message
        if kind == 1:
            transactions.setdefault(key, {"offers": {}})
        elif key in transactions:
            state = transactions[key]
            server = options.get(54)
            if not server or len(server) != 4:
                continue
            if kind == 2 and address != bytes(4):
                state["offers"][server] = address
            elif kind == 3 and server in state["offers"] and state["offers"][server] == options.get(50):
                state["requested"] = (server, options[50])
            elif kind == 5 and address != bytes(4) and state.get("requested") == (server, address):
                return str(ipaddress.IPv4Address(address))
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture")
    args = parser.parse_args()
    try:
        with open(args.capture, "rb") as stream:
            lease = find_lease(pcap_frames(stream))
    except (OSError, ValueError) as error:
        print(error, file=sys.stderr)
        return 1
    if not lease:
        print("No matching DHCP DISCOVER/OFFER/REQUEST/ACK exchange", file=sys.stderr)
        return 1
    print(f"DHCP lease acknowledged: {lease}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
