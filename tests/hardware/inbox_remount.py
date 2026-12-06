"""Verify the synthetic inbox and software remount with an attached spare drive."""

import argparse
import hashlib
import json
import re
import time

from usb_persistence import expect, reset, send, serial


SOURCE = b"# Synthetic development report\nVerified storage readback on the bench.\n"
DIGEST = hashlib.sha256(SOURCE).hexdigest()
RECEIPT = re.compile(rb"INBOX_(?:SAVED|REPLAY) ([0-9a-f]{32}) ([0-9a-f]{64}) ([0-9]+)")


def read_receipt(port):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        line = port.readline().strip()
        match = RECEIPT.fullmatch(line)
        if match:
            identifier, digest, size = (value.decode("ascii") for value in match.groups())
            if digest != DIGEST or int(size) != len(SOURCE):
                raise RuntimeError("Inbox receipt did not match the fixture")
            return identifier
        if line.startswith(b"ERR "):
            raise RuntimeError(line.decode("ascii", errors="replace"))
    raise TimeoutError("Missing inbox receipt")


def verify_inbox(port):
    send(port, "inbox-demo")
    identifier = read_receipt(port)

    send(port, f"inbox-read {identifier}")
    port.timeout = 5
    data = port.read(len(SOURCE))
    port.timeout = 0.25
    if data != SOURCE:
        raise RuntimeError("Inbox source bytes did not match the fixture")
    expect(port, f"INBOX_READ {identifier}".encode())

    send(port, f"inbox-meta {identifier}")
    port.timeout = 5
    metadata = json.loads(port.readline())
    port.timeout = 0.25
    if (metadata["project_id"] != "demo-project" or metadata["verification_state"] != "reported"
            or metadata["ingested_at"] is not None):
        raise RuntimeError("Invalid synthetic provenance")
    expect(port, f"INBOX_READ {identifier}".encode())

    send(port, "inbox-find StOrAgE")
    expect(port, f"MATCH {identifier} {DIGEST} {len(SOURCE)}".encode())
    return identifier


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="ESP32 USB-to-UART port")
    args = parser.parse_args()

    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=2)
    port.port = args.port
    port.dtr = port.rts = False
    with port:
        reset(port)
        expect(port, b"usb_storage: READY")
        mounted = True
        try:
            identifier = verify_inbox(port)
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
            mounted = False
            send(port, f"inbox-read {identifier}")
            expect(port, b"ERR 503 storage unavailable")
            send(port, "mount")
            expect(port, b"MOUNTED")
            mounted = True
            send(port, "inbox-demo")
            expect(port, f"INBOX_REPLAY {identifier} {DIGEST} {len(SOURCE)}".encode())
        finally:
            if mounted:
                send(port, "eject")
                expect(port, b"EJECTED safe to remove")

    print(f"M2 inbox, offline search and software remount passed for {identifier}")
    print(f"SHA-256 {DIGEST}")


if __name__ == "__main__":
    main()
