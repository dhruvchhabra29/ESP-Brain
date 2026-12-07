"""Verify start, mutual radio exclusion and stop using ephemeral bench credentials."""

import argparse
import secrets
import subprocess
import sys
import tempfile
from pathlib import Path

from usb_persistence import expect, reset, send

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
        send(port, "link-status")
        expect(port, b"LINK inactive")
        start(port, "esp-brain-test-" + secrets.token_hex(4), secrets.token_hex(16),
              certificate.read_text(), key.read_text())
        try:
            send(port, "link-status")
            expect(port, b"LINK active https://192.168.4.1/")
            send(port, "nim-mock")
            expect(port, b"ERR 429 command queue full")
            send(port, "status")
            expect(port, b"STATE READY")
        finally:
            send(port, "link-stop")
            expect(port, b"LINK inactive")
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
    print("HTTPS hotspot startup, radio isolation, offline storage and shutdown passed.")


if __name__ == "__main__":
    main()
