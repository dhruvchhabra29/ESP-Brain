"""Verify offline cache access, source invalidation and bounded health reports on the ESP32."""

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
    key, token = secrets.token_hex(6), secrets.token_hex(32)
    project, reader = "m6-test", "m6-reader"
    digest = hashlib.sha256(token.encode()).hexdigest()
    body = f"# Query\nDid {key} pass?\n\n# Answer\nSynthetic result.\n".encode()
    with port:
        reset(port)
        expect(port, b"usb_storage: READY")
        granted = False
        try:
            send(port, "health wiki 0 2026-12-07 60")
            line_matching(port, rb"HEALTH checked=[0-9]+ .*capacity=[0-9]+ next=[0-9]+ more=[01]")
            raw = upload(port, f"inbox-add {project} cache uart {key} - 2025-01-01 {len(body)} Test",
                         body, b"INBOX")
            first = upload(port, f"wiki-add {project} cache {key} - {raw} {len(body)}", body, b"WIKI")
            cached = upload(port, f"cache-add {project} {first} fixture example/model - {len(body)}",
                            body, b"CACHE")
            send(port, f"client-grant {reader} foreign read {digest}")
            expect(port, f"CLIENT_GRANTED {reader}".encode())
            granted = True
            send(port, f"client-read {reader} {token} cache foreign {cached}")
            line_matching(port, rb"ERR 404 .*")
            send(port, f"client-revoke {reader}")
            expect(port, f"CLIENT_REVOKED {reader}".encode())
            granted = False
            send(port, f"client-grant {reader} {project} read {digest}")
            expect(port, f"CLIENT_GRANTED {reader}".encode())
            granted = True
            command = f"client-read {reader} {token} cache {project} {cached}"
            send(port, command)
            if response(port, f"CLIENT_READ {cached}".encode()) != body:
                raise RuntimeError("Cache body differs from saved answer")
            upload(port, f"wiki-add {project} cache {key} {first} {raw} {len(body)}", body, b"WIKI")
            send(port, command)
            line_matching(port, rb"ERR 404 .*")
        finally:
            if granted:
                send(port, f"client-revoke {reader}")
                expect(port, f"CLIENT_REVOKED {reader}".encode())
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
    print("Bounded health report, scoped cache lookup and revision invalidation passed.")


if __name__ == "__main__":
    main()
