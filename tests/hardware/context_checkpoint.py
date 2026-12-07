"""Exercise M3 context compilation and persistent checkpoints on the UART bench."""

import argparse
import hashlib
import json
import secrets

import serial

from usb_persistence import expect, reset, send
from vault_workflow import line_matching, upload


SOURCE = b"# M3 synthetic observation\nPolicyfixture records authorized storage progress.\n"
DRAFT = b"# M3 synthetic wiki\nPolicyfixture earlier draft.\n"
UPDATE = b"# M3 synthetic wiki\nPolicyfixture current draft.\n"


def response(port, footer):
    header = line_matching(port, rb"CLIENT_BODY ([0-9]+)")
    size = int(header[1])
    if not 0 < size <= 4096:
        raise RuntimeError("Unexpected context response size")
    port.timeout = 5
    text = port.read(size)
    port.timeout = 0.25
    if len(text) != size:
        raise RuntimeError("Incomplete context response")
    expect(port, footer)
    return text


def save_checkpoint(port, command):
    send(port, command)
    receipt = line_matching(port, rb"CHECKPOINT_(?:SAVED|REPLAY) ([0-9a-f]{32}) ([0-9a-f]{64}) ([0-9]+)")
    return receipt[1].decode(), receipt[2].decode(), int(receipt[3])


def workflow(port):
    author, reader = "m3-context-author", "m3-context-reader"
    project, topic = "m3-context", "decisions"
    author_token, reader_token = [secrets.token_hex(32) for _ in range(2)]
    granted = set()

    def grant(name, token, role):
        digest = hashlib.sha256(token.encode("ascii")).hexdigest()
        send(port, f"client-grant {name} {project} {role} {digest}")
        expect(port, f"CLIENT_GRANTED {name}".encode())
        granted.add(name)

    def revoke(name):
        send(port, f"client-revoke {name}")
        expect(port, f"CLIENT_REVOKED {name}".encode())
        granted.discard(name)

    def wiki(parent, body):
        return upload(port, f"wiki-add {project} {topic} overview {parent} {source} {len(body)}",
                      body, b"WIKI")

    try:
        grant(author, author_token, "read-contribute")
        grant(reader, reader_token, "read")
        source = upload(port, f"client-add {author} {author_token} {project} {topic} report-1 "
                              f"- 2026-12-07 {len(SOURCE)} Checkpoint source", SOURCE, b"INBOX")
        foreign = upload(port, f"inbox-add m3-foreign {topic} fixture report-1 - 2026-12-07 "
                               f"{len(SOURCE)} Foreign source", SOURCE, b"INBOX")
        earlier = wiki("-", DRAFT)
        latest = wiki(earlier, UPDATE)

        base = f"{author} {author_token} {project} {topic} policyfixture"
        send(port, f"client-context {base} json 2048 current")
        current = response(port, b"CONTEXT")
        sources = [item["id"] for item in json.loads(current)["sources"]]
        if latest not in sources or source not in sources or earlier in sources or foreign in sources:
            raise RuntimeError("Current package included a historical or unauthorized source")

        send(port, f"client-context {base} json 256 history")
        truncated = response(port, b"CONTEXT")
        if len(truncated) > 256 or not json.loads(truncated)["budget_truncated"]:
            raise RuntimeError("Budget was not enforced or marked")

        send(port, f"client-checkpoint {reader} {reader_token} {project} {topic} * json 1024 current")
        expect(port, b"ERR 403 project scope or permission denied")
        first, digest, size = save_checkpoint(port, f"client-checkpoint {base} json 2048 current")
        if len(current) != size or hashlib.sha256(current).hexdigest() != digest:
            raise RuntimeError("Stored checkpoint differs from the current package")
        latest_id, latest_digest, latest_size = save_checkpoint(
            port, f"client-checkpoint {base} md 2048 history"
        )
        replay = save_checkpoint(port, f"client-checkpoint {base} md 2048 history")
        if replay != (latest_id, latest_digest, latest_size):
            raise RuntimeError("Checkpoint retry did not replay the same immutable record")

        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
        reset(port)
        expect(port, b"usb_storage: READY")
        send(port, f"client-restore {reader} {reader_token} {project} {topic} latest")
        historical = response(port, f"CHECKPOINT_READ {latest_id}".encode())
        if (len(historical) != latest_size or hashlib.sha256(historical).hexdigest() != latest_digest
                or earlier.encode() not in historical or latest.encode() not in historical):
            raise RuntimeError("Latest checkpoint did not restore the requested history")
        send(port, f"client-restore {reader} {reader_token} {project} {topic} {first}")
        if response(port, f"CHECKPOINT_READ {first}".encode()) != current:
            raise RuntimeError("Original checkpoint did not restore byte for byte")

        revoke(reader)
        send(port, f"client-restore {reader} {reader_token} {project} {topic} latest")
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
        reset(port)
        expect(port, b"usb_storage: READY")
        workflow(port)
        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
    print("M3 hardware passed: authorized contribution, current/history context, budget and restart restoration")


if __name__ == "__main__":
    main()
