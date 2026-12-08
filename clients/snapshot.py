"""Create and verify encrypted snapshots of a quiescent ESP Brain FAT32 vault."""

import argparse
import hashlib
import io
import json
import os
import secrets
import stat
import tempfile
import zipfile
from pathlib import Path, PurePosixPath

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.scrypt import Scrypt

if __package__:
    from .private_input import read_secret
else:
    from private_input import read_secret


MAGIC = b"ESPBRAIN-SNAPSHOT-1\n"
LIMIT = 64 * 1024 * 1024
MAX_FILES = 24000
FILE_LIMIT = 8192
ALLOWED_COLLECTIONS = {
    ("v1", "records"),
    ("v2", "raw", "inbox"),
    ("v2", "wiki", "revisions"),
    ("v2", "checkpoints"),
    ("v2", "jobs"),
    ("v2", "cache"),
}


def valid_relative(name):
    parts = PurePosixPath(name).parts
    if len(parts) < 4 or PurePosixPath(name).as_posix() != name:
        return False
    identity, filename = parts[-2:]
    return (
        parts[:-2] in ALLOWED_COLLECTIONS
        and len(identity) == 32
        and all(c in "0123456789abcdef" for c in identity)
        and filename in {"manifest.json", "note.md", "provenance.json"}
    )


def key_for(password, salt):
    return Scrypt(salt=salt, length=32, n=2**17, r=8, p=1).derive(password)


def checked_records(bundle):
    infos = bundle.infolist()
    if len(infos) > MAX_FILES or sum(info.file_size for info in infos) > LIMIT:
        raise ValueError("Snapshot exceeds vault limits")
    paths = set()
    for info in infos:
        if (not valid_relative(info.filename) or info.filename in paths or info.file_size > FILE_LIMIT
                or info.is_dir() or stat.S_ISLNK(info.external_attr >> 16)):
            raise ValueError("Snapshot contains an invalid record path or size")
        paths.add(info.filename)
    manifests = {name for name in paths if name.endswith("/manifest.json")}
    if not manifests:
        raise ValueError("Vault has no committed records")
    expected = set()
    for manifest in manifests:
        directory = manifest.removesuffix("/manifest.json")
        doc = json.loads(bundle.read(manifest))
        if not isinstance(doc, dict):
            raise ValueError("Invalid vault manifest")
        version = doc.get("schema_version")
        if type(version) is not int or version not in (1, 2) or doc.get("id") != directory.split("/")[-1]:
            raise ValueError("Invalid vault manifest")
        if directory.startswith(("v1/", "v2/jobs/")) != (version == 1):
            raise ValueError("Manifest version disagrees with its collection")
        files = [("note.md", "size", "sha256")]
        if version == 2:
            files.append(("provenance.json", "provenance_size", "provenance_sha256"))
        expected.add(manifest)
        for filename, size_key, hash_key in files:
            name = f"{directory}/{filename}"
            if name not in paths:
                raise ValueError("Incomplete vault record")
            body = bundle.read(name)
            size = doc.get(size_key)
            if (not body or type(size) is not int or size != len(body)
                    or doc.get(hash_key) != hashlib.sha256(body).hexdigest()):
                raise ValueError("Vault record integrity failure")
            expected.add(name)
    if paths != expected:
        raise ValueError("Snapshot contains an orphaned file")
    return len(manifests)


def create(root, destination, password):
    root = root.resolve()
    if root.name != "esp-brain" or not root.is_dir():
        raise ValueError("Select the esp-brain vault directory on an ejected filesystem")
    output = io.BytesIO()
    count = total = 0
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as bundle:
        for parts in sorted(ALLOWED_COLLECTIONS):
            directory = root.joinpath(*parts)
            if not directory.exists():
                continue
            if any(root.joinpath(*parts[:i]).is_symlink() for i in range(1, len(parts) + 1)):
                raise ValueError("Vault collection contains a symbolic link")
            for record in sorted(directory.iterdir()):
                if record.name in {".DS_Store"} or record.name.startswith("._"):
                    continue
                if record.name.endswith(".pending"):
                    continue
                if not record.is_dir() or record.is_symlink() or not valid_relative(
                    f"{record.relative_to(root).as_posix()}/manifest.json"
                ):
                    raise ValueError("Unexpected entry inside a vault collection")
                for source in sorted(record.iterdir()):
                    if source.name in {".DS_Store"} or source.name.startswith("._"):
                        continue
                    name = source.relative_to(root).as_posix()
                    if not valid_relative(name) or source.is_symlink() or not source.is_file():
                        raise ValueError("Unexpected file inside a vault record")
                    with source.open("rb") as handle:
                        data = handle.read(FILE_LIMIT + 1)
                    count += 1
                    total += len(data)
                    if len(data) > FILE_LIMIT or count > MAX_FILES or total > LIMIT:
                        raise ValueError("Vault exceeds snapshot limits")
                    bundle.writestr(name, data)
    data = output.getvalue()
    with zipfile.ZipFile(io.BytesIO(data)) as bundle:
        records = checked_records(bundle)
    salt, nonce = secrets.token_bytes(16), secrets.token_bytes(12)
    prefix = MAGIC + salt + nonce
    encrypted = AESGCM(key_for(password, salt)).encrypt(nonce, data, prefix)
    handle = open_exclusive(destination)
    try:
        with handle:
            handle.write(prefix)
            handle.write(encrypted)
            handle.flush()
            os.fsync(handle.fileno())
    except OSError:
        destination.unlink(missing_ok=True)
        raise
    return records


def open_exclusive(path):
    fd = os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    return os.fdopen(fd, "wb")


def restore(snapshot, destination, password):
    if destination.name != "esp-brain" or destination.exists() or destination.is_symlink():
        raise ValueError("Restore requires a new esp-brain directory")
    with snapshot.open("rb") as handle:
        payload = handle.read(LIMIT + MAX_FILES * 256 + 1)
    overhead = len(MAGIC) + 28
    if not payload.startswith(MAGIC) or not overhead + 16 < len(payload) <= LIMIT + MAX_FILES * 256:
        raise ValueError("Invalid snapshot header or size")
    salt, nonce = payload[len(MAGIC):len(MAGIC) + 16], payload[len(MAGIC) + 16:overhead]
    try:
        data = AESGCM(key_for(password, salt)).decrypt(nonce, payload[overhead:], payload[:overhead])
    except InvalidTag as exc:
        raise ValueError("Snapshot authentication failed") from exc
    with zipfile.ZipFile(io.BytesIO(data)) as bundle:
        records = checked_records(bundle)
        # The temporary tree shares the destination filesystem. Rename publishes it as one directory.
        with tempfile.TemporaryDirectory(prefix=".esp-brain-restore-", dir=destination.parent) as temp:
            staging = Path(temp) / "esp-brain"
            staging.mkdir(mode=0o700)
            for name in bundle.namelist():
                path = staging.joinpath(*PurePosixPath(name).parts)
                path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
                with open_exclusive(path) as handle:
                    handle.write(bundle.read(name))
                    handle.flush()
                    os.fsync(handle.fileno())
            if destination.exists() or destination.is_symlink():
                raise ValueError("Restore destination appeared during staging")
            staging.rename(destination)
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["create", "restore"])
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    try:
        password = read_secret("Independent snapshot passphrase: ").encode()
        if len(password) < 16:
            parser.error("Use a passphrase of at least 16 bytes")
        if args.action == "create":
            if password != read_secret("Confirm passphrase: ").encode():
                parser.error("Passphrases differ")
            records = create(args.source, args.destination, password)
        else:
            records = restore(args.source, args.destination, password)
    except (ValueError, OSError, zipfile.BadZipFile) as error:
        parser.exit(1, f"Snapshot failed: {error}\n")
    print(f"{args.action}: verified {records} records")


if __name__ == "__main__":
    main()
