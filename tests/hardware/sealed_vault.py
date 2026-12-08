"""Prepare and verify a synthetic sealed vault on a separate physical USB drive."""

import argparse
import hashlib
import secrets
import sys
import tempfile
from pathlib import Path

from usb_persistence import expect, reset, send
from vault_workflow import upload

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from clients.hotspot import connect
from clients.snapshot import create, open_vault_key, restore
from clients.vault_key import unlock


def board(port, key):
    reset(port)
    expect(port, b"usb_storage: LOCKED")
    wrong = bytes([key[0] ^ 1]) + key[1:]
    send(port, "vault-unlock")
    expect(port, b"BODY 32")
    port.write(wrong)
    expect(port, b"ERR 403 vault key rejected")
    send(port, "status")
    expect(port, b"STATE LOCKED")
    unlock(port, key)
    payload = b"# Synthetic sealed vault write\n" + secrets.token_hex(12).encode() + b"\n"
    source = upload(port, f"inbox-add sealed-bench recovery uart {secrets.token_hex(8)} - - "
                    f"{len(payload)} Synthetic encrypted write", payload, b"INBOX")
    send(port, "eject")
    expect(port, b"EJECTED safe to remove")
    reset(port)
    expect(port, b"usb_storage: LOCKED")
    unlock(port, key)
    try:
        send(port, f"inbox-read {source}")
        port.timeout = 5
        try:
            if port.read(len(payload)) != payload:
                raise RuntimeError("The saved synthetic record differed after cold mount")
        finally:
            port.timeout = 0.25
        expect(port, f"INBOX_READ {source}".encode())
    finally:
        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
    print(f"Sealed USB write and readback passed. Record {source}, SHA-256 {hashlib.sha256(payload).hexdigest()}.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("key_file", type=Path)
    subcommands = parser.add_subparsers(dest="operation", required=True)
    prepare = subcommands.add_parser("prepare")
    prepare.add_argument("plaintext_source", type=Path, help="Quiescent synthetic esp-brain vault")
    prepare.add_argument("target_volume", type=Path, help="Separate mounted spare FAT32 USB drive")
    verify = subcommands.add_parser("verify")
    verify.add_argument("--port", required=True)
    args = parser.parse_args()
    key = open_vault_key(args.key_file)
    if args.operation == "prepare":
        source = args.plaintext_source.resolve()
        target = args.target_volume.resolve()
        if not target.is_mount() or source.stat().st_dev == target.stat().st_dev:
            parser.error("Select a separate mounted volume for the encrypted vault")
        if (target / "esp-brain").exists() or (target / "esp-brain").is_symlink():
            parser.error("The target volume already has an ESP Brain vault")
        with tempfile.TemporaryDirectory(prefix="esp-brain-sealed-test-") as directory:
            snapshot = Path(directory) / "sealed-bench.snapshot"
            password = secrets.token_bytes(32)
            records = create(source, snapshot, password)
            if restore(snapshot, target / "esp-brain", password, vault_key=key) != records:
                raise RuntimeError("The new vault record count differs")
        print(f"Sealed test drive prepared with {records} synthetic records.")
    else:
        with connect(args.port) as port:
            board(port, key)


if __name__ == "__main__":
    main()
