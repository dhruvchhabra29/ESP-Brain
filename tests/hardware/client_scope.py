"""Check M3 client scope and revocation using ephemeral synthetic credentials."""

import argparse
import hashlib
import json
import secrets

import serial

from usb_persistence import expect, reset, send
from vault_workflow import line_matching, upload


REPORT = b"# M3 synthetic access fixture\nThe guardfixture word is allowed only by project.\n"


def recreate(port, project):
    return upload(port, f"inbox-add {project} scope m3-fixture scope-fixture - - "
                        f"{len(REPORT)} Synthetic access check", REPORT, b"INBOX")


def mount_ready(port):
    reset(port)
    expect(port, b"usb_storage: READY")


def protected_read(port, name, token, project, identifier, *, metadata=False):
    command = "client-meta" if metadata else "client-read"
    send(port, f"{command} {name} {token} inbox {project} {identifier}")
    header = line_matching(port, rb"CLIENT_BODY ([0-9]+)")
    size = int(header[1])
    if not 0 < size <= 8192:
        raise RuntimeError("Unexpected response length")
    port.timeout = 5
    data = port.read(size)
    port.timeout = 0.25
    expect(port, f"CLIENT_READ {identifier}".encode())
    return data


def verify(port):
    first = recreate(port, "m3-allowed")
    other = recreate(port, "m3-other")
    reader, contributor = "m3-bench-reader", "m3-bench-contributor"
    token, write_token, invalid = [secrets.token_hex(32) for _ in range(3)]
    granted = set()

    def grant(name, value, role):
        digest = hashlib.sha256(value.encode("ascii")).hexdigest()
        send(port, f"client-grant {name} m3-allowed {role} {digest}")
        expect(port, f"CLIENT_GRANTED {name}".encode())
        granted.add(name)

    def revoke(name):
        send(port, f"client-revoke {name}")
        expect(port, f"CLIENT_REVOKED {name}".encode())
        granted.discard(name)

    try:
        grant(reader, token, "read")
        grant(contributor, write_token, "contribute")
        send(port, f"client-read {reader} {invalid} inbox m3-allowed {first}")
        expect(port, b"ERR 401 invalid client credential")
        send(port, f"client-read {contributor} {write_token} inbox m3-allowed {first}")
        expect(port, b"ERR 403 project scope or permission denied")
        send(port, f"client-find {reader} {token} inbox m3-other * guardfixture")
        expect(port, b"ERR 403 project scope or permission denied")
        send(port, f"client-meta {reader} {token} inbox m3-allowed {other}")
        line_matching(port, rb"ERR 404 .*")

        if protected_read(port, reader, token, "m3-allowed", first) != REPORT:
            raise RuntimeError("Authorized body mismatch")
        metadata = json.loads(protected_read(port, reader, token, "m3-allowed", first, metadata=True))
        if metadata["project_id"] != "m3-allowed":
            raise RuntimeError("Authorized provenance mismatch")
        send(port, f"client-find {reader} {token} inbox m3-allowed scope guardfixture")
        matches = []
        for _ in range(9):
            line = line_matching(port, rb"(?:MATCH ([0-9a-f]{32}) [0-9a-f]{64} [0-9]+|CLIENT_FIND_END)")
            if line[1] is None:
                break
            matches.append(line[1].decode())
        if matches != [first]:
            raise RuntimeError("Client search returned unexpected records")

        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
        mount_ready(port)
        if protected_read(port, reader, token, "m3-allowed", first) != REPORT:
            raise RuntimeError("Client grant did not persist across reboot")
        revoke(reader)
        revoke(contributor)
        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
        mount_ready(port)
        send(port, f"client-read {reader} {token} inbox m3-allowed {first}")
        expect(port, b"ERR 401 invalid client credential")
    finally:
        for name in sorted(granted):
            revoke(name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    args = parser.parse_args()
    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    port.port = args.port
    port.dtr = port.rts = False
    with port:
        mount_ready(port)
        verify(port)
        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
    print("M3 hardware passed: credential checks, role denial, project isolation, persistent grant and revocation")


if __name__ == "__main__":
    main()
