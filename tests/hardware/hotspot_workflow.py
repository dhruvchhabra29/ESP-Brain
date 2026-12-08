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
from vault_workflow import line_matching, upload

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from clients.hotspot import connect, start


def verify_https(port, certificate, source, token):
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


def verify_shared_uplink(port):
    def state():
        send(port, "nim-status")
        return line_matching(port, rb"NIM result=.*")[0]

    def probe(payload, expected):
        frame = json.dumps(payload, separators=(",", ":")).encode()
        send(port, f"nim-uplink {len(frame)}")
        expect(port, f"BODY {len(frame)}".encode())
        port.write(frame)
        expect(port, b"LINK_UPLINK mode=apsta", budget=15)
        send(port, "link-status")
        active, restored, result, complete = False, False, None, False
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            line = port.readline().strip()
            if line == b"LINK active https://192.168.4.1/":
                active = True
            elif line == b"LINK_UPLINK mode=ap":
                restored = True
            elif line.startswith(b"NIM result="):
                result = line.split()[1].removeprefix(b"result=")
            elif line.startswith(b"NIM_HEAP "):
                complete = True
            if active and complete:
                break
        if not active or not restored or not complete or result != expected:
            raise RuntimeError(f"Shared radio probe did not finish with {expected.decode()} and an active hotspot")

    before = state()
    probe({"wifi_scan": True}, b"ok")
    probe({"wifi_only": True, "ssid": "esp-brain-absent-" + secrets.token_hex(6),
           "wifi_password": secrets.token_hex(16)}, b"network")
    if state() != before:
        raise RuntimeError("Wi-Fi-only probes changed the saved provider state")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--shared-uplink", action="store_true",
                        help="Check AP+STA scan and failed association without internet traffic")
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
            verify_https(port, certificate, source, token)
            if args.shared_uplink:
                verify_shared_uplink(port)
                verify_https(port, certificate, source, token)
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
    if args.shared_uplink:
        print("Shared radio scan, absent network fallback, and unchanged provider state passed.")


if __name__ == "__main__":
    main()
