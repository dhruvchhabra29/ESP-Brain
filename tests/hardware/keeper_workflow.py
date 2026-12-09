"""Exercise the persistent, explicitly reviewed offline BrainKeeper lifecycle."""

import argparse
import hashlib
import json
import secrets
import sys
import time
from pathlib import Path

import serial

from context_checkpoint import response
from usb_persistence import expect, pause_hotspot, reset, resume_hotspot, send
from vault_workflow import line_matching, upload

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from clients.report import request as structured_request


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    args = parser.parse_args()
    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    port.port = args.port
    port.dtr = port.rts = False
    key = secrets.token_hex(8)
    evidence = f"# M5 fixture\nVerified checkout {key}.\n".encode()
    clients = set()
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

            topic = "semantic-" + key
            report = structured_request({
                "contributor": "keeper-author", "source_id": key, "project": "m5-fixture", "topic": topic,
                "title": "Reviewed fixture", "created_at": None, "coverage_start": "2026-12-07",
                "coverage_end": "2026-12-07", "facts": ["A synthetic report was received."], "decisions": [],
                "progress": [], "next_steps": ["Verify restored context."], "questions": [], "evidence": [],
                "access_limitations": ["Only the synthetic harness was inspected."], "uncertainty": [],
            })
            author, reader = "keeper-author", "keeper-reader"
            author_token, reader_token = secrets.token_hex(32), secrets.token_hex(32)

            def grant(client, token, role):
                digest = hashlib.sha256(token.encode()).hexdigest()
                send(port, f"client-grant {client} m5-fixture {role} {digest}")
                expect(port, f"CLIENT_GRANTED {client}".encode())
                clients.add(client)

            def revoke(client):
                send(port, f"client-revoke {client}")
                expect(port, f"CLIENT_REVOKED {client}".encode())
                clients.discard(client)

            grant(author, author_token, "contribute")
            semantic_source = report["body"].encode()
            semantic_id = upload(port, f"client-add {author} {author_token} m5-fixture {topic} {key} - 2026-12-07 "
                                 f"{len(semantic_source)} Reviewed fixture", semantic_source, b"INBOX")
            revoke(author)
            send(port, f"keeper-prepare {semantic_id}")
            old_digest = line_matching(port, rb"KEEPER " + semantic_id.encode() + rb" review ([0-9a-f]{64}) -")[1]

            def infer(digest, outcome, retry=False):
                payload = json.dumps({"source": semantic_id, "source_hash": digest, "input_limit": 2048,
                                      "utc": int(time.time()), "mock_report": True, "retry": retry}).encode()
                send(port, f"nim-live {len(payload)}")
                expect(port, f"BODY {len(payload)}".encode())
                port.write(payload)
                if retry:
                    line_matching(port, rb"NIM_RETRY next_utc=[0-9]+")
                status = line_matching(port, rb"NIM result=" + outcome + rb" phase=[0-9]+ attempts=([0-9]+) .*?")
                if retry and status[1] != b"2":
                    raise RuntimeError("Mock provider did not recover after exactly one retry")
                line_matching(port, rb"NIM_HEAP .*?")

            restore_hotspot = pause_hotspot(port)
            try:
                infer("0" * 64, b"config")
                infer(hashlib.sha256(semantic_source).hexdigest(), b"ok", retry=True)
            finally:
                if restore_hotspot:
                    resume_hotspot(port)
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
            revision = line_matching(port, rb"KEEPER " + semantic_id.encode() + rb" archived [0-9a-f]{64} ([0-9a-f]{32})")[1]
            grant(reader, reader_token, "read")
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
            reset(port)
            expect(port, b"usb_storage: READY")
            context = f"client-context {reader} {reader_token} m5-fixture {topic} @{semantic_id} json 2048 current"
            send(port, context)
            package = response(port, b"CONTEXT")
            ids = [item["id"] for item in json.loads(package)["sources"]]
            if semantic_id not in ids or revision.decode() not in ids:
                raise RuntimeError("The second scoped client did not receive the original and derived evidence; "
                                   f"returned={ids}, expected={[semantic_id, revision.decode()]}, "
                                   f"package={package.decode('utf-8', errors='replace')[:1200]}")
            revoke(reader)
            send(port, context)
            expect(port, b"ERR 401 invalid client credential")
        finally:
            for client in sorted(clients):
                revoke(client)
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
    print("Structured report, mock provider review, reboot context, replay and client revocation passed.")


if __name__ == "__main__":
    main()
