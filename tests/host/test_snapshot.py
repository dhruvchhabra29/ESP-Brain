"""Verify self-contained encrypted output and atomic restore on an independent directory."""

import errno
import hashlib
import json
import os
import secrets
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from clients import snapshot


class SnapshotTest(unittest.TestCase):
    def test_round_trip_and_rejections(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            original = base / "source" / "esp-brain"
            identity = "a" * 32
            record = original / "v2" / "raw" / "inbox" / identity
            record.mkdir(parents=True)
            body, provenance = b"Synthetic report\n", b'{"schema_version":2}\n'
            (record / "note.md").write_bytes(body)
            (record / "provenance.json").write_bytes(provenance)
            manifest = {
                "schema_version": 2, "id": identity, "size": len(body),
                "sha256": hashlib.sha256(body).hexdigest(), "provenance_size": len(provenance),
                "provenance_sha256": hashlib.sha256(provenance).hexdigest(),
            }
            (record / "manifest.json").write_text(json.dumps(manifest))
            encrypted = base / "synthetic.snapshot"
            password = secrets.token_bytes(32)
            with patch("clients.snapshot.os.fsync", side_effect=OSError("simulated I/O failure")):
                with self.assertRaisesRegex(OSError, "simulated"):
                    snapshot.create(original, encrypted, password)
            self.assertFalse(encrypted.exists())
            self.assertEqual(snapshot.create(original, encrypted, password), 1)
            encrypted_bytes = encrypted.read_bytes()
            with self.assertRaises(FileExistsError):
                snapshot.create(original, encrypted, password)
            self.assertEqual(encrypted.read_bytes(), encrypted_bytes)
            self.assertNotIn(body, encrypted_bytes)
            restored = base / "restored"
            restored.mkdir()
            target = restored / "esp-brain"
            with self.assertRaisesRegex(ValueError, "authentication failed"):
                snapshot.restore(encrypted, target, secrets.token_bytes(32))
            self.assertFalse(target.exists())
            damaged = base / "damaged.snapshot"
            ciphertext = bytearray(encrypted.read_bytes())
            ciphertext[-1] ^= 1
            damaged.write_bytes(ciphertext)
            with self.assertRaisesRegex(ValueError, "authentication failed"):
                snapshot.restore(damaged, target, password)
            with patch("clients.snapshot.os.fsync", side_effect=OSError("simulated I/O failure")):
                with self.assertRaisesRegex(OSError, "simulated"):
                    snapshot.restore(encrypted, target, password)
            self.assertFalse(target.exists())
            self.assertEqual(snapshot.restore(encrypted, target, password), 1)
            restored_record = target / record.relative_to(original)
            self.assertEqual((restored_record / "note.md").read_bytes(), body)
            self.assertEqual((restored_record / "provenance.json").read_bytes(), provenance)
            self.assertEqual((restored_record / "manifest.json").read_bytes(),
                             json.dumps(manifest, separators=(",", ":")).encode() + b"\n")
            sealed_parent = base / "sealed"
            sealed_parent.mkdir()
            sealed = sealed_parent / "esp-brain"
            vault_key = secrets.token_bytes(32)
            self.assertEqual(snapshot.restore(encrypted, sealed, password, vault_key=vault_key), 1)
            sealed_record = sealed / record.relative_to(original)
            self.assertNotIn(body, (sealed_record / "note.md").read_bytes())
            with self.assertRaisesRegex(ValueError, "require their vault key"):
                snapshot.create(sealed, base / "missing-key.snapshot", password)
            with self.assertRaisesRegex(ValueError, "authentication failed"):
                snapshot.create(sealed, base / "wrong-vault-key.snapshot", password,
                                vault_key=secrets.token_bytes(32))
            repacked = base / "repacked.snapshot"
            self.assertEqual(snapshot.create(sealed, repacked, password, vault_key=vault_key), 1)
            repacked_parent = base / "repacked"
            repacked_parent.mkdir()
            repacked_vault = repacked_parent / "esp-brain"
            self.assertEqual(snapshot.restore(repacked, repacked_vault, password), 1)
            self.assertEqual((repacked_vault / record.relative_to(original) / "note.md").read_bytes(), body)
            (sealed_record / "note.md").write_bytes((sealed_record / "provenance.json").read_bytes())
            with self.assertRaisesRegex(ValueError, "authentication failed"):
                snapshot.create(sealed, base / "substituted.snapshot", password, vault_key=vault_key)
            with self.assertRaisesRegex(ValueError, "requires a new"):
                snapshot.restore(encrypted, target, password)
            (record / "manifest.json").write_text("[]")
            with self.assertRaisesRegex(ValueError, "Invalid vault manifest"):
                snapshot.create(original, base / "malformed.snapshot", password)
            (record / "manifest.json").write_text('{"schema_version":1,' + json.dumps(manifest)[1:])
            with self.assertRaisesRegex(ValueError, "Duplicate manifest"):
                snapshot.create(original, base / "duplicate.snapshot", password)
            (record / "manifest.json").write_text(json.dumps(manifest))
            (record / "note.md").write_bytes(b"corrupt")
            with self.assertRaisesRegex(ValueError, "integrity failure"):
                snapshot.create(original, base / "corrupt.snapshot", password)

    @unittest.skipIf(os.name == "nt", "Windows uses exclusive rename for publication")
    def test_exclusive_publish_without_hard_links(self):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            stage, final = base / "staged", base / "encrypted.snapshot"
            stage.write_bytes(b"synthetic ciphertext")
            with patch("clients.snapshot.os.link", side_effect=OSError(errno.ENOTSUP, "No hard links")):
                with patch("clients.snapshot.os.fsync", side_effect=OSError("simulated I/O failure")):
                    with self.assertRaisesRegex(OSError, "simulated"):
                        snapshot.publish_snapshot(stage, final)
                self.assertFalse(final.exists())
                snapshot.publish_snapshot(stage, final)
                with self.assertRaises(FileExistsError):
                    snapshot.publish_snapshot(stage, final)
            self.assertEqual(final.read_bytes(), stage.read_bytes())


if __name__ == "__main__":
    unittest.main()
