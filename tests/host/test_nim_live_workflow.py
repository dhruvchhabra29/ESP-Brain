"""Verify that a live workflow requires approval and retains failed reports."""

import contextlib
import hashlib
import io
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "hardware"))
import nim_live_workflow
import nim_probe


class LiveWorkflowTest(unittest.TestCase):
    def test_board_scan_deduplicates_and_escapes_names(self):
        def collect(port, configuration, access_points):
            self.assertEqual(configuration, {"wifi_scan": True})
            access_points.extend([("my\x1b[2Jwifi", -31, 1, 3), ("my\x1b[2Jwifi", -63, 6, 3), ("open", -69, 11, 0)])
            return b"ok"

        terminal = io.StringIO()
        with (patch.object(nim_probe, "request_live", side_effect=collect),
              patch.object(nim_probe, "private_prompt", return_value="example-passphrase") as prompt,
              patch("builtins.input", side_effect=["2", "1"]), contextlib.redirect_stderr(terminal)):
            values = nim_probe.pick_wifi(object())
        self.assertEqual(values, {"ssid": "my\x1b[2Jwifi", "wifi_password": "example-passphrase"})
        self.assertEqual(terminal.getvalue().count("my\\x1b[2Jwifi"), 1)
        self.assertNotIn("\x1b", terminal.getvalue())
        prompt.assert_called_once_with("Wi-Fi password: ")

    def run_fixture(self, outcome, approval):
        source, revision = "a" * 32, "b" * 32
        output = io.StringIO()
        saved = {}

        def upload(port, command, body, kind):
            self.assertEqual(kind, b"INBOX")
            saved["digest"] = hashlib.sha256(body).hexdigest()
            return source

        def invoke(port, credentials):
            self.assertEqual(credentials["source"], source)
            self.assertEqual(credentials["source_hash"], saved["digest"])
            self.assertTrue(credentials["disable_thinking"])
            return outcome

        def review(port, marker):
            self.assertIn(source.encode(), marker)
            return f"Synthetic review of {source} SHA-256 {saved['digest']}".encode()

        with (patch.object(nim_live_workflow, "upload", side_effect=upload),
              patch.object(nim_live_workflow, "verify_report") as verify,
              patch.object(nim_live_workflow, "request_live", side_effect=invoke),
              patch.object(nim_live_workflow, "response", side_effect=review) as response,
              patch.object(nim_live_workflow, "send") as send,
              patch.object(nim_live_workflow, "expect"),
              patch.object(nim_live_workflow, "line_matching", return_value=(None, revision.encode())),
              patch.object(nim_live_workflow, "reset") as reset,
              patch("builtins.input", return_value=approval),
              contextlib.redirect_stdout(output)):
            credentials = {"key": "unprinted-fixture"}
            result = nim_live_workflow.workflow(object(), credentials)
            self.assertEqual(credentials, {})
            self.assertNotIn("unprinted-fixture", output.getvalue())
            return result, output.getvalue(), verify.call_count, response.called, send, reset.called

    def test_failed_exchange_preserves_evidence(self):
        result, log, checks, reviewed, send, restarted = self.run_fixture(b"network", "y")
        self.assertEqual((result, checks, reviewed, restarted), (1, 2, False, False))
        self.assertIn("LIVE retained", log)
        send.assert_not_called()

    def test_bound_proposal_requires_approval(self):
        result, log, checks, reviewed, send, restarted = self.run_fixture(b"ok", "n")
        self.assertEqual((result, checks, reviewed, restarted), (0, 2, True, False))
        self.assertIn("LIVE pending-review", log)
        self.assertEqual(send.call_count, 1)

    def test_approved_proposal_verifies_after_restart(self):
        result, log, checks, reviewed, send, restarted = self.run_fixture(b"ok", "y")
        self.assertEqual((result, checks, reviewed, restarted), (0, 3, True, True))
        self.assertIn("reboot-readback=verified", log)
        self.assertTrue(any(call.args[1].startswith("keeper-approve ") for call in send.call_args_list))

    def test_retry_checks_retained_fixture_before_transmission(self):
        evidence = nim_live_workflow.fixture("0123456789")
        digest = hashlib.sha256(evidence).hexdigest()
        source = "c" * 32
        with (patch.object(nim_live_workflow, "read_report", return_value=evidence),
              patch.object(nim_live_workflow, "request_live", return_value=b"wait") as invoke,
              patch.object(nim_live_workflow, "verify_report"),
              patch.object(nim_live_workflow, "upload") as upload,
              contextlib.redirect_stdout(io.StringIO())):
            with self.assertRaisesRegex(RuntimeError, "verified synthetic fixture"):
                nim_live_workflow.workflow(object(), {}, source, "0" * 64)
            invoke.assert_not_called()
            self.assertEqual(nim_live_workflow.workflow(object(), {}, source, digest), 1)
            invoke.assert_called_once()
            upload.assert_not_called()


if __name__ == "__main__":
    unittest.main()
