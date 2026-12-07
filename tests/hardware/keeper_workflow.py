"""Exercise the persistent, explicitly reviewed offline BrainKeeper lifecycle."""

import argparse
import hashlib
import json
import secrets
import time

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

            semantic_source = evidence + b"A second synthetic report.\n"
            semantic_id = upload(port, f"inbox-add m5-fixture testing uart {key}-semantic - 2026-12-07 "
                                 f"{len(semantic_source)} Semantic fixture", semantic_source, b"INBOX")
            send(port, f"keeper-prepare {semantic_id}")
            old_digest = line_matching(port, rb"KEEPER " + semantic_id.encode() + rb" review ([0-9a-f]{64}) -")[1]

            def infer(digest, outcome):
                payload = json.dumps({"source": semantic_id, "source_hash": digest,
                                      "utc": int(time.time()), "mock_report": True}).encode()
                send(port, f"nim-live {len(payload)}")
                expect(port, f"BODY {len(payload)}".encode())
                port.write(payload)
                line_matching(port, rb"NIM result=" + outcome + rb" .*?")
                line_matching(port, rb"NIM_HEAP .*?")

            infer("0" * 64, b"config")
            infer(hashlib.sha256(semantic_source).hexdigest(), b"ok")
            send(port, f"keeper-approve {semantic_id} {old_digest.decode()}")
            expect(port, b"ERR 400 storage operation failed (errno=22)")
            send(port, f"keeper-review {semantic_id}")
            proposal = response(port, f"KEEPER_REVIEW {semantic_id}".encode())
            if b"Synthetic provider proposal" not in proposal:
                raise RuntimeError("Validated provider output did not reach the review journal")
            new_digest = hashlib.sha256(proposal).hexdigest()
            send(port, f"keeper-approve {semantic_id} {new_digest}")
            expect(port, f"approved {new_digest} -".encode())
            send(port, f"keeper-apply {semantic_id}")
            line_matching(port, rb"KEEPER " + semantic_id.encode() + rb" archived [0-9a-f]{64} [0-9a-f]{32}")
        finally:
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
    print("BrainKeeper offline review, reboot replay, deduplication and mock provider publication passed.")


if __name__ == "__main__":
    main()
