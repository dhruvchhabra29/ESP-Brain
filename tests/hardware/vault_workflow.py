"""Verify the M2 vault on a spare, attached FAT32 drive over UART."""

import argparse
import hashlib
import json
import re
import time

import serial

from usb_persistence import expect, reset, send


REPORT = b"# Synthetic M2 report\r\nThe zirconium fixture passed.\n"
FIRST = b"# Synthetic page\nInitial zirconium finding.\n"
SECOND = b"# Synthetic page\nUpdated zirconium finding.\n"


def line_matching(port, pattern):
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        line = port.readline().strip()
        match = re.fullmatch(pattern, line)
        if match:
            return match
        if line.startswith(b"ERR "):
            raise RuntimeError(line.decode("ascii", errors="replace"))
    raise TimeoutError(f"Missing UART response matching {pattern!r}")


def upload(port, arguments, body, kind, end=b"\n"):
    port.write(arguments.encode("utf-8") + end)
    expect(port, f"BODY {len(body)}".encode())
    port.write(body)
    pattern = kind + rb"_(?:SAVED|REPLAY) ([0-9a-f]{32}) ([0-9a-f]{64}) ([0-9]+)"
    result = line_matching(port, pattern)
    if result[2].decode() != hashlib.sha256(body).hexdigest() or int(result[3]) != len(body):
        raise RuntimeError("Save receipt does not match the exact body")
    return result[1].decode()


def verify_workflow(port):
    def raw(project, topic, key):
        return upload(
            port, f"inbox-add {project} {topic} m2-test {key} - 2026-12-07 "
                  f"{len(REPORT)} Synthetic café", REPORT, b"INBOX", end=b"\r\n",
        )

    def publish(parent, source, body):
        return upload(
            port, f"wiki-add m2-a storage findings {parent} {source} {len(body)}",
            body, b"WIKI",
        )

    send(port, "inbox-add m2-a storage m2-test missing-title - - 4")
    expect(port, b"ERR 400 invalid argument")
    send(port, "wiki-add m2-a storage findings - broken 4")
    expect(port, b"ERR 400 invalid argument")

    large = b"Multi-line synthetic UART frame.\r\n" * 210
    upload(port, f"inbox-add m2-large storage m2-test uart-frame - - {len(large)} "
                 "Long UART fixture", large, b"INBOX")
    source = raw("m2-a", "storage", "first")
    sibling = raw("m2-a", "unrelated", "second")
    outside = raw("m2-b", "storage", "third")
    send(port, "vault-index")
    line_matching(port, rb"INDEX records=[0-9]+ partial=[01]")
    send(port, f"inbox-duplicate {source}")
    expect(port, f"DUPLICATE {sibling}".encode())
    send(port, f"inbox-duplicate {outside}")
    expect(port, b"DUPLICATE -")

    hits = []
    offset = 0
    for _ in range(64):
        send(port, f"vault-find inbox m2-a storage {offset} zirconium")
        for _ in range(9):
            match = line_matching(port, rb"MATCH ([0-9a-f]{32}) [0-9a-f]{64} [0-9]+|FIND next=([0-9]+) more=([01])")
            if match[1] is None:
                break
            hits.append(match[1].decode())
        else:
            raise RuntimeError("Search page exceeded the match limit")
        if match[3] == b"0":
            break
        next_offset = int(match[2])
        if next_offset <= offset:
            raise RuntimeError("Search pagination did not advance")
        offset = next_offset
    else:
        raise RuntimeError("Search exceeded the fixture's page budget")
    if hits != [source]:
        raise RuntimeError(f"Unexpected scoped search results: {hits}")

    revision1 = publish("-", source, FIRST)
    revision2 = publish(revision1, source, SECOND)
    send(port, f"wiki-add m2-a storage findings - {source} {len(SECOND)}")
    expect(port, f"BODY {len(SECOND)}".encode())
    port.write(SECOND)
    line_matching(port, rb"ERR 409 .*")

    send(port, f"wiki-read {revision1}")
    port.timeout = 5
    previous = port.read(len(FIRST))
    port.timeout = 0.25
    if previous != FIRST:
        raise RuntimeError("Previous wiki revision did not survive")
    expect(port, f"WIKI_READ {revision1}".encode())
    send(port, f"wiki-meta {revision2}")
    port.timeout = 5
    metadata = json.loads(port.readline())
    port.timeout = 0.25
    if (metadata["source_id"] != source or metadata["parent_id"] != revision1
            or metadata["source_sha256"] != hashlib.sha256(REPORT).hexdigest()):
        raise RuntimeError("Wiki evidence or parent link did not match")
    expect(port, f"WIKI_READ {revision2}".encode())

    send(port, "eject")
    expect(port, b"EJECTED safe to remove")
    send(port, "mount")
    expect(port, b"MOUNTED")
    send(port, "wiki-head m2-a storage findings")
    expect(port, f"HEAD {revision2} more=0".encode())
    send(port, f"inbox-duplicate {source}")
    expect(port, f"DUPLICATE {sibling}".encode())
    return revision2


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
        try:
            revision = verify_workflow(port)
        finally:
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
    print(f"M2 structured intake, filters, deduplication, wiki history and remount passed. Head {revision}")


if __name__ == "__main__":
    main()
