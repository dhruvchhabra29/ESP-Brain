"""Exercise the persistent, explicitly reviewed offline BrainKeeper lifecycle."""

import argparse
import hashlib
import secrets

import serial

from context_checkpoint import response
from usb_persistence import expect, reset, send
from vault_workflow import line_matching, upload


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    args = parser.parse_args()
    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    port.port = args.port
    port.dtr = port.rts = False
    key = secrets.token_hex(8)
    evidence = f"# M5 fixture\nVerified checkout {key}.\n".encode()
    with port:
        reset(port)
        expect(port, b"usb_storage: READY")
        try:
            def contribute(source_key):
                return upload(port, f"inbox-add m5-fixture testing uart {source_key} - 2026-12-07 "
                              f"{len(evidence)} M5 fixture", evidence, b"INBOX")

            report = contribute(key)
            send(port, f"keeper-prepare {report}")
            draft_sha = line_matching(port, rb"KEEPER " + report.encode() + rb" review ([0-9a-f]{64}) -")[1]
            send(port, f"keeper-apply {report}")
            expect(port, b"review " + draft_sha + b" -")
            send(port, f"keeper-review {report}")
            draft = response(port, f"KEEPER_REVIEW {report}".encode())
            if hashlib.sha256(draft).hexdigest().encode() != draft_sha or key.encode() not in draft:
                raise RuntimeError("Review returned different evidence or checksum")
            send(port, f"keeper-approve {report} {'0' * 64}")
            expect(port, b"ERR 400 storage operation failed (errno=22)")
            send(port, f"keeper-approve {report} {draft_sha.decode()}")
            expect(port, b"approved " + draft_sha + b" -")
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
            reset(port)
            expect(port, b"usb_storage: READY")
            send(port, f"keeper-apply {report}")
            record = line_matching(port, rb"KEEPER " + report.encode() + rb" archived " + draft_sha + rb" ([0-9a-f]{32})")[1]
            send(port, f"keeper-apply {report}")
            expect(port, draft_sha + b" " + record)
            duplicate = contribute(key + "-duplicate")
            send(port, f"keeper-prepare {duplicate}")
            expect(port, f"KEEPER {duplicate} duplicate - -".encode())
        finally:
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
    print("BrainKeeper draft, approval, reboot publication, replay and deduplication passed.")


if __name__ == "__main__":
    main()
