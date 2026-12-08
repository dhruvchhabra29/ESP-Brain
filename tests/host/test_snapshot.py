"""Verify self-contained encrypted output and atomic restore on an independent directory."""

import hashlib
import json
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
            with self.assertRaises(FileExistsError):
                snapshot.create(original, encrypted, password)
            self.assertNotIn(body, encrypted.read_bytes())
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
            self.assertEqual((target / record.relative_to(original) / "note.md").read_bytes(), body)
            with self.assertRaisesRegex(ValueError, "requires a new"):
                snapshot.restore(encrypted, target, password)
            (record / "manifest.json").write_text("[]")
            with self.assertRaisesRegex(ValueError, "Invalid vault manifest"):
                snapshot.create(original, base / "malformed.snapshot", password)
            (record / "manifest.json").write_text(json.dumps(manifest))
            (record / "note.md").write_bytes(b"corrupt")
            with self.assertRaisesRegex(ValueError, "integrity failure"):
                snapshot.create(original, base / "corrupt.snapshot", password)


if __name__ == "__main__":
    unittest.main()
