import importlib.util
import io
import pathlib
import struct
import unittest


spec = importlib.util.spec_from_file_location(
    "check_dhcp_pcap", pathlib.Path(__file__).resolve().parents[1] / "scripts/check-dhcp-pcap.py")
checker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(checker)


def frame(kind, xid=b"abcd", address=b"\x0a\x00\x02\x0f", server=b"\x0a\x00\x02\x02",
          requested=b"\x0a\x00\x02\x0f"):
    client = kind in (1, 3)
    bootp = bytearray(240)
    bootp[:3] = bytes((1 if client else 2, 1, 6))
    bootp[4:8] = xid
    bootp[16:20] = bytes(4) if client else address
    bootp[28:34] = b"abcdef"
    bootp[236:240] = b"\x63\x82\x53\x63"
    bootp.extend((53, 1, kind))
    if kind in (2, 3, 5):
        bootp.extend((54, 4))
        bootp.extend(server)
    if kind == 3:
        bootp.extend((50, 4))
        bootp.extend(requested)
    bootp.append(255)
    udp = struct.pack("!HHHH", 68 if client else 67, 67 if client else 68,
                      len(bootp) + 8, 0) + bootp
    ip = bytearray(20)
    ip[0], ip[9] = 0x45, 17
    ip[2:4] = (20 + len(udp)).to_bytes(2, "big")
    return bytes(12) + b"\x08\x00" + ip + udp


def capture(frames):
    header = b"\xd4\xc3\xb2\xa1" + struct.pack("<HHIIII", 2, 4, 0, 0, 65535, 1)
    return header + b"".join(struct.pack("<IIII", 0, 0, len(f), len(f)) + f for f in frames)


class DhcpCaptureTests(unittest.TestCase):
    def test_complete_exchange(self):
        frames = [frame(i) for i in (1, 1, 2, 3, 5)]
        self.assertEqual(checker.find_lease(checker.pcap_frames(io.BytesIO(capture(frames)))),
                         "10.0.2.15")

    def test_requires_matching_transaction_and_address(self):
        self.assertIsNone(checker.find_lease([frame(1), frame(2, b"xxxx"), frame(3), frame(5)]))
        self.assertIsNone(checker.find_lease([frame(1), frame(2), frame(3),
                                              frame(5, address=b"1234")]))
        self.assertIsNone(checker.find_lease([frame(1), frame(2), frame(3, server=b"1234"), frame(5)]))
        self.assertIsNone(checker.find_lease([frame(1), frame(2), frame(3, requested=b"1234"), frame(5)]))
        self.assertIsNone(checker.find_lease([frame(1), frame(2), frame(3), frame(5, server=b"1234")]))
        self.assertIsNone(checker.find_lease([frame(1), frame(2)]))

    def test_truncated_packets_and_capture(self):
        self.assertIsNone(checker.dhcp_message(frame(1)[:-1]))
        with self.assertRaises(ValueError):
            list(checker.pcap_frames(io.BytesIO(capture([frame(1)])[:-1])))
        with self.assertRaises(ValueError):
            list(checker.pcap_frames(io.BytesIO(b"bad")))


if __name__ == "__main__":
    unittest.main()
