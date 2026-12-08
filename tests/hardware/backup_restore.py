"""Verify encrypted synthetic backups on the host or two mounted test volumes."""

import argparse
import os
import secrets
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from clients.snapshot import create, restore


def compile_record_reader(output):
    storage = ROOT / "firmware" / "components" / "storage"
    command = [
        os.environ.get("CC", "cc"), "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror",
        "-I", str(storage / "include"), str(storage / "record_store.c"),
        str(Path(__file__).with_suffix(".c")), "-o", str(output),
    ]
    if sys.platform != "darwin":
        command.append("-lcrypto")
    subprocess.run(command, check=True)


def verify_rejection(archive, restore_root, password):
    try:
        restore(archive, restore_root, password)
    except ValueError as error:
        if str(error) != "Snapshot authentication failed":
            raise
    else:
        raise RuntimeError("Restore accepted an unauthenticated snapshot")
    if restore_root.exists():
        raise RuntimeError("Failed restore published a vault")


def run_test(source_parent, restore_parent, work):
    reader = work / "record-reader"
    compile_record_reader(reader)
    password = secrets.token_bytes(32)
    archive = work / "fixture.snapshot"
    with (
        tempfile.TemporaryDirectory(prefix="esp-brain-source-", dir=source_parent) as source,
        tempfile.TemporaryDirectory(prefix="esp-brain-target-", dir=restore_parent) as target,
    ):
        source_vault = Path(source) / "esp-brain"
        restore_vault = Path(target) / "esp-brain"
        subprocess.run([reader, "create"], cwd=source, check=True)
        expected = {
            path.relative_to(source_vault): path.read_bytes()
            for path in source_vault.rglob("*")
            if path.is_file()
        }

        records = create(source_vault, archive, password)
        if records != sum(path.name == "manifest.json" for path in expected):
            raise RuntimeError("Backup omitted synthetic records")

        verify_rejection(archive, restore_vault, secrets.token_bytes(32))
        damaged = work / "damaged.snapshot"
        ciphertext = bytearray(archive.read_bytes())
        ciphertext[-1] ^= 1
        damaged.write_bytes(ciphertext)
        verify_rejection(damaged, restore_vault, password)

        if restore(archive, restore_vault, password) != records:
            raise RuntimeError("The restored record count differs")
        subprocess.run([reader, "verify"], cwd=target, check=True)
        actual = {
            path.relative_to(restore_vault): path.read_bytes()
            for path in restore_vault.rglob("*")
            if path.is_file()
        }
        if actual != expected:
            raise RuntimeError("The restored vault differs from the synthetic source")
        return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-volume", type=Path, help="Already mounted disposable source volume")
    parser.add_argument("--restore-volume", type=Path, help="Already mounted disposable independent restore volume")
    args = parser.parse_args()
    volumes = (args.source_volume, args.restore_volume)
    if bool(volumes[0]) != bool(volumes[1]):
        parser.error("Supply both volume paths for a mounted-media test")
    if volumes[0]:
        source, target = (path.resolve() for path in volumes)
        if not source.is_mount() or not target.is_mount() or source.stat().st_dev == target.stat().st_dev:
            parser.error("Choose two different mounted volumes")
        location = "two distinct mounted volumes"
    else:
        location = "temporary host directories"

    with tempfile.TemporaryDirectory(prefix="esp-brain-backup-test-") as directory:
        work = Path(directory)
        if not volumes[0]:
            source = target = work
        records = run_test(source, target, work)
    print(f"Encrypted backup and byte-for-byte restore passed for {records} records on {location}.")
    print("The host-built firmware record verifier checked the restored records.")
    print("ESP32 boot, encryption of the live vault, and VPN behavior were outside this test.")


if __name__ == "__main__":
    main()
