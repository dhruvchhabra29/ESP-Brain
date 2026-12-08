"""Verify start, mutual radio exclusion and stop using ephemeral bench credentials."""

import argparse
import hashlib
import json
import secrets
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from usb_persistence import expect, pause_hotspot, reset, resume_hotspot, send
from vault_workflow import upload

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from clients.hotspot import connect, start


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as temp, connect(args.port) as port:
        directory = Path(temp)
        certificate, key = directory / "certificate.pem", directory / "key.pem"
        subprocess.run([
            "openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
            "-nodes", "-days", "2", "-subj", "/CN=192.168.4.1",
            "-addext", "subjectAltName=IP:192.168.4.1",
            "-out", str(certificate), "-keyout", str(key),
        ], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        reset(port)
        expect(port, b"usb_storage: READY")
        body = b"# Synthetic hotspot report\nAuthorized exact-source context.\n"
        source = upload(port, f"inbox-add link-fixture storage uart {secrets.token_hex(4)} - - "
                              f"{len(body)} Hotspot fixture", body, b"INBOX")
        token = secrets.token_hex(32)
        digest = hashlib.sha256(token.encode()).hexdigest()
        send(port, f"client-grant link-reader link-fixture read {digest}")
        expect(port, b"CLIENT_GRANTED link-reader")
        restore_hotspot = pause_hotspot(port)
        try:
            start(port, "esp-brain-test-" + secrets.token_hex(4), secrets.token_hex(16),
                  certificate.read_text(), key.read_text(), peer_audit=True)
            send(port, "link-status")
            expect(port, b"LINK active https://192.168.4.1/")
            send(port, "nim-mock")
            expect(port, b"ERR 429 command queue full")
            send(port, "status")
            expect(port, b"STATE READY")
            frame = bytearray(json.dumps({"certificate": certificate.read_text(), "client": "link-reader",
                                          "project": "link-fixture", "token": token, "source": source,
                                          "utc": int(time.time())}, separators=(",", ":")).encode())
            try:
                send(port, f"link-check {len(frame)}")
                expect(port, f"BODY {len(frame)}".encode())
                port.write(frame)
            finally:
                frame[:] = bytes(len(frame))
            expect(port, b"LINK_CHECK authorized=200 scoped=1 denied=403 rejected=401", budget=20)
            send(port, "link-peers")
            expect(port, b"LINK_PEERS stations=0 context=0 restore=0 denied=0")
        finally:
            pause_hotspot(port)
            send(port, "client-revoke link-reader")
            expect(port, b"CLIENT_REVOKED link-reader")
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
            if restore_hotspot:
                resume_hotspot(port)
    print("HTTPS hotspot, local verified TLS and scoped authorization, offline storage and shutdown passed.")


if __name__ == "__main__":
    main()
