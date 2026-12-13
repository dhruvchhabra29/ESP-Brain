"""Create and verify encrypted snapshots of a quiescent ESP Brain FAT32 vault."""

import argparse
import errno
import hashlib
import io
import json
import os
import platform
import secrets
import shutil
import stat
import subprocess
import tempfile
import zipfile
from itertools import chain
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
MANIFEST_LIMIT = 319
PROVENANCE_LIMIT = 1024
VAULT_MARKER = "vault.enc"
VAULT_MARKER_TEXT = b"ESP Brain sealed vault v1"
VAULT_OVERHEAD = 28
ENTRY_LIMITS = {"manifest.json": MANIFEST_LIMIT, "note.md": FILE_LIMIT, "provenance.json": PROVENANCE_LIMIT}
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
        kind = stat.S_IFMT(info.external_attr >> 16)
        if (not valid_relative(info.filename) or info.filename in paths or info.is_dir()
                or kind not in (0, stat.S_IFREG) or info.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED)
                or info.file_size > ENTRY_LIMITS[PurePosixPath(info.filename).name]):
            raise ValueError("Snapshot contains an invalid record path or size")
        paths.add(info.filename)
    manifests = {name for name in paths if name.endswith("/manifest.json")}
    if not manifests:
        raise ValueError("Vault has no committed records")
    expected = set()
    canonical = {}
    for manifest in manifests:
        directory = manifest.removesuffix("/manifest.json")
        doc = json.loads(bundle.read(manifest), object_pairs_hook=unique_fields)
        if not isinstance(doc, dict):
            raise ValueError("Invalid vault manifest")
        version = doc.get("schema_version")
        if type(version) is not int or version not in (1, 2) or doc.get("id") != directory.split("/")[-1]:
            raise ValueError("Invalid vault manifest")
        if directory.startswith(("v1/", "v2/jobs/")) != (version == 1):
            raise ValueError("Manifest version disagrees with its collection")
        fields = {"schema_version": version, "id": doc["id"]}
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
            digest = hashlib.sha256(body).hexdigest()
            if not body or type(size) is not int or size != len(body) or doc.get(hash_key) != digest:
                raise ValueError("Vault record integrity failure")
            fields.update({size_key: size, hash_key: digest})
            expected.add(name)
        if doc.keys() != fields.keys():
            raise ValueError("Invalid vault manifest fields")
        # The firmware requires its exact compact JSON spelling and trailing newline.
        canonical[manifest] = json.dumps(fields, separators=(",", ":")).encode() + b"\n"
    if paths != expected:
        raise ValueError("Snapshot contains an orphaned file")
    return canonical


def unique_fields(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("Duplicate manifest field")
        result[key] = value
    return result


def seal(cipher, label, data):
    nonce = secrets.token_bytes(12)
    return nonce + cipher.encrypt(nonce, data, label.encode("ascii"))


def unseal(cipher, label, data):
    if len(data) < VAULT_OVERHEAD:
        raise ValueError("Encrypted vault file is truncated")
    try:
        return cipher.decrypt(data[:12], data[12:], label.encode("ascii"))
    except InvalidTag as error:
        raise ValueError("Vault key or encrypted record authentication failed") from error


def _validate_windows_private(filepath: Path) -> None:
    """Verify a file is private to the current user on Windows using ACLs."""
    username = os.environ.get("USERNAME", "")
    if not username:
        return
    try:
        result = subprocess.run(
            ["icacls", str(filepath)],
            capture_output=True, text=True, check=False,
        )
        output = (result.stdout + result.stderr).upper()
        for identity in ("EVERYONE", "BUILTIN\\\\USERS", "NT AUTHORITY\\\\AUTHENTICATED USERS"):
            if identity in output:
                raise ValueError("Use an owner-only vault key file")
    except (subprocess.SubprocessError, FileNotFoundError, OSError):
        pass


def open_vault_key(path):
    with path.open("rb") as handle:
        info = os.fstat(handle.fileno())
        if not stat.S_ISREG(info.st_mode):
            raise ValueError("Use an owner-only vault key file")
        if platform.system() == "Windows":
            _validate_windows_private(path)
        elif info.st_uid != os.getuid() or info.st_mode & 0o077:
            raise ValueError("Use an owner-only vault key file")
        key = handle.read(33)
    if len(key) != 32:
        raise ValueError("Vault key file must contain exactly 32 random bytes")
    return key


def read_vault_file(path, label, limit, cipher):
    if path.is_symlink() or not path.is_file():
        raise ValueError("Unexpected file inside a vault record")
    with path.open("rb") as handle:
        data = handle.read(limit + (VAULT_OVERHEAD if cipher else 0) + 1)
    if len(data) > limit + (VAULT_OVERHEAD if cipher else 0):
        raise ValueError("Vault exceeds snapshot limits")
    return unseal(cipher, label, data) if cipher else data


def create(root, destination, password, *, vault_key=None):
    root = root.resolve()
    if root.name != "esp-brain" or not root.is_dir():
        raise ValueError("Select the esp-brain vault directory on an ejected filesystem")
    marker = root / VAULT_MARKER
    sealed = marker.exists() or marker.is_symlink()
    if sealed != (vault_key is not None):
        raise ValueError("Encrypted vaults require their vault key")
    cipher = AESGCM(vault_key) if sealed else None
    if cipher and read_vault_file(marker, VAULT_MARKER, len(VAULT_MARKER_TEXT), cipher) != VAULT_MARKER_TEXT:
        raise ValueError("Encrypted vault marker is invalid")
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
                    if not valid_relative(name):
                        raise ValueError("Unexpected file inside a vault record")
                    data = read_vault_file(source, name, ENTRY_LIMITS[source.name], cipher)
                    count += 1
                    total += len(data)
                    if count > MAX_FILES or total > LIMIT:
                        raise ValueError("Vault exceeds snapshot limits")
                    bundle.writestr(name, data)
    data = output.getvalue()
    with zipfile.ZipFile(io.BytesIO(data)) as bundle:
        records = len(checked_records(bundle))
    salt, nonce = secrets.token_bytes(16), secrets.token_bytes(12)
    prefix = MAGIC + salt + nonce
    encrypted = AESGCM(key_for(password, salt)).encrypt(nonce, data, prefix)
    with tempfile.TemporaryDirectory(prefix=".esp-brain-snapshot-", dir=destination.parent) as temporary:
        staged = Path(temporary) / "snapshot"
        with open_exclusive(staged) as handle:
            handle.write(prefix)
            handle.write(encrypted)
            handle.flush()
            os.fsync(handle.fileno())
        publish_snapshot(staged, destination)
    return records


def publish_snapshot(staged, destination):
    if os.name == "nt":
        # Windows rename refuses an existing destination.
        staged.rename(destination)
        return
    try:
        os.link(staged, destination)
    except OSError as error:
        if error.errno not in {errno.EPERM, errno.ENOTSUP, errno.EOPNOTSUPP, errno.ENOSYS}:
            raise
        # FAT32 and some network volumes have no hard links. Preserve exclusive creation.
        handle = open_exclusive(destination)
        try:
            with handle, staged.open("rb") as source:
                shutil.copyfileobj(source, handle)
                handle.flush()
                os.fsync(handle.fileno())
        except BaseException:
            destination.unlink(missing_ok=True)
            raise


def open_exclusive(path):
    fd = os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    return os.fdopen(fd, "wb")


def restore(snapshot, destination, password, *, vault_key=None):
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
    cipher = AESGCM(vault_key) if vault_key is not None else None
    with zipfile.ZipFile(io.BytesIO(data)) as bundle:
        manifests = checked_records(bundle)
        # The temporary tree shares the destination filesystem. Rename publishes it as one directory.
        with tempfile.TemporaryDirectory(prefix=".esp-brain-restore-", dir=destination.parent) as temp:
            staging = Path(temp) / "esp-brain"
            staging.mkdir(mode=0o700)
            files = ((name, manifests[name] if name in manifests else bundle.read(name)) for name in bundle.namelist())
            if cipher:
                files = chain(((VAULT_MARKER, VAULT_MARKER_TEXT),), files)
            for name, content in files:
                path = staging.joinpath(*PurePosixPath(name).parts)
                path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
                with open_exclusive(path) as handle:
                    handle.write(seal(cipher, name, content) if cipher else content)
                    handle.flush()
                    os.fsync(handle.fileno())
            if destination.exists() or destination.is_symlink():
                raise ValueError("Restore destination appeared during staging")
            staging.rename(destination)
    return len(manifests)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["create", "restore"])
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--vault-key-file", type=Path,
                        help="Read an encrypted vault for create, or restore into an encrypted vault")
    args = parser.parse_args()
    try:
        password = read_secret("Independent snapshot passphrase: ").encode()
        if len(password) < 16:
            parser.error("Use a passphrase of at least 16 bytes")
        key = open_vault_key(args.vault_key_file) if args.vault_key_file else None
        if args.action == "create":
            if password != read_secret("Confirm passphrase: ").encode():
                parser.error("Passphrases differ")
            records = create(args.source, args.destination, password, vault_key=key)
        else:
            records = restore(args.source, args.destination, password, vault_key=key)
    except (ValueError, OSError, zipfile.BadZipFile) as error:
        parser.exit(1, f"Snapshot failed: {error}\n")
    print(f"{args.action}: verified {records} records")


if __name__ == "__main__":
    main()
