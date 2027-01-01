#!/usr/bin/env python3
"""Create fresh /data preseed files for the daily-lifecycle QMP tests.

The production account record is stored by the kernel behind a checksummed
record; this script computes the same on-disk format so a QEMU run can start
at a known password account or boot-health state without first walking the
setup UI.  Test-only: the password is a fixed test value.
"""
import argparse
import hashlib
import os
import struct

ACCOUNT_MAGIC = 0x31544155
ACCOUNT_VERSION = 1
ACCOUNT_SIZE = 192
ACCOUNT_USER_ID = 1000
ACCOUNT_ITERATIONS = 600000
ACCOUNT_PASSWORD_SET = 1 << 3
BOOT_MAGIC = 0x31545342
BOOT_VERSION = 1
BOOT_SIZE = 196
BOOT_FLAG_RECOVERY_REQUESTED = 1 << 0
BOOT_FLAG_UPDATE_ROLLBACK_PENDING = 1 << 3
BOOT_UPDATE_APPLIED = 1
BOOT_UPDATE_NONE = 0
BOOT_RESULT_FAILED = 3
TEST_PASSWORD = b"locktest9"


def account_record():
    salt = bytes(range(16))
    digest = hashlib.pbkdf2_hmac("sha256", TEST_PASSWORD, salt,
                                 ACCOUNT_ITERATIONS, 32)
    username = b"user"
    display = b"Local user"
    head = struct.pack("<8I", ACCOUNT_MAGIC, ACCOUNT_VERSION, ACCOUNT_SIZE,
                       ACCOUNT_USER_ID, ACCOUNT_ITERATIONS,
                       ACCOUNT_PASSWORD_SET, 0, 1767225600)
    body = (head + username.ljust(32, b"\0") + display.ljust(64, b"\0") +
            salt + digest + bytes(16))
    assert len(body) == ACCOUNT_SIZE
    return body + hashlib.sha256(body).digest()


def boot_record(boot_attempts, update_state, update_build, release, flags):
    head = struct.pack("<11I", BOOT_MAGIC, BOOT_VERSION, BOOT_SIZE,
                       boot_attempts, 0, 0,
                       BOOT_RESULT_FAILED if flags & BOOT_FLAG_RECOVERY_REQUESTED
                       else 0,
                       update_state, 0, update_build, flags)
    release_bytes = release.encode("ascii")
    assert len(release_bytes) < 64
    body = (head + release_bytes.ljust(64, b"\0") +
            (bytes([0xA5]) + bytes(31)) +
            bytes(32) + bytes(24))
    assert len(body) == BOOT_SIZE
    return body + hashlib.sha256(body).digest()


def write(path, data):
    with open(path, "wb") as handle:
        handle.write(data)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output-dir", required=True)
    parser.add_argument("--mode", required=True,
                        choices=["login-power", "recovery", "update-fail"])
    args = parser.parse_args()
    os.makedirs(args.output_dir, exist_ok=True)
    manifest = ["D|0755|system", "D|0755|home"]
    if args.mode in ("login-power", "update-fail"):
        path = os.path.join(args.output_dir, "account.bin")
        write(path, account_record())
        manifest.append("F|0600|%s|system/.os-account-v1" % path)
    if args.mode == "recovery":
        path = os.path.join(args.output_dir, "boot-state.bin")
        write(path, boot_record(2, BOOT_UPDATE_NONE, 0, "", 
                                BOOT_FLAG_RECOVERY_REQUESTED))
        manifest.append("F|0600|%s|system/.os-boot-state-v1" % path)
    if args.mode == "update-fail":
        path = os.path.join(args.output_dir, "boot-state.bin")
        # The next boot moves APPLIED -> VERIFYING and raises the boot
        # attempt counter; a second unfinished boot marks the update rolled
        # back and requests recovery.
        write(path, boot_record(0, BOOT_UPDATE_APPLIED, 8, "os-0.8", 0))
        manifest.append("F|0600|%s|system/.os-boot-state-v1" % path)
    manifest_path = os.path.join(args.output_dir, "manifest.txt")
    with open(manifest_path, "w", encoding="ascii") as handle:
        handle.write("\n".join(manifest) + "\n")
    print(manifest_path)


if __name__ == "__main__":
    main()
