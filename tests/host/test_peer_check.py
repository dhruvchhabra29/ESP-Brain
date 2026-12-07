"""Exercise the second-device check's expected protection and restore sequence."""

import hashlib
import json
import unittest
from unittest.mock import Mock, patch

from clients.brainlink import BrainLinkError
from clients.peer_check import check


class PeerCheckTest(unittest.TestCase):
    def test_checkpoint_and_revocation(self):
        source = "a" * 32
        checkpoint = json.dumps({"sources": [{"id": source}]}).encode()
        link = Mock()
        link.request.side_effect = [
            BrainLinkError(403),
            checkpoint,
            checkpoint,
            BrainLinkError(401),
        ]
        settings = {"project": "fixture", "topic": "storage", "source": source,
                    "checkpoint": "b" * 32, "checkpoint_hash": hashlib.sha256(checkpoint).hexdigest()}
        with patch("clients.peer_check.time.sleep"), patch("builtins.print"):
            check(link, settings, 30)
        self.assertEqual([invocation.args[0] for invocation in link.request.call_args_list],
                         ["context", "context", "restore", "restore"])
        self.assertEqual(link.request.call_args_list[1].kwargs["source_id"], source)

    def test_wrong_project_must_be_denied(self):
        link = Mock()
        link.request.return_value = b"{}"
        with self.assertRaisesRegex(RuntimeError, "outside the project scope"):
            check(link, {"project": "fixture", "topic": "storage", "source": "a" * 32}, 30)
        link.request.assert_called_once()

    def test_restore_only_does_not_wait_for_owner(self):
        source = "a" * 32
        checkpoint = json.dumps({"sources": [{"id": source}]}).encode()
        link = Mock()
        link.request.side_effect = [BrainLinkError(403), checkpoint, checkpoint]
        settings = {"project": "fixture", "topic": "storage", "source": source,
                    "checkpoint": "b" * 32, "checkpoint_hash": hashlib.sha256(checkpoint).hexdigest()}
        with patch("clients.peer_check.time.sleep") as sleep, patch("builtins.print"):
            check(link, settings, 30, restore_only=True)
        sleep.assert_not_called()
        self.assertEqual(link.request.call_count, 3)


if __name__ == "__main__":
    unittest.main()
