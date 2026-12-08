import contextlib
import hashlib
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from clients import chatgpt_import, claude_integration, codex_integration, import_report, local_model, note


class AssistantImportTest(unittest.TestCase):
    base = ["--project", "example", "--topic", "storage"]

    def invoke(self, module, *args):
        stdout = io.StringIO()
        with patch.object(sys, "argv", [module.__name__, *self.base, *map(str, args)]), contextlib.redirect_stdout(stdout):
            module.main()
        return stdout.getvalue()

    def test_preview_stable_when_dates_and_session_are_unknown(self):
        for module, inputs in [
            (codex_integration, ["--facts", "Synthetic decision"]),
            (claude_integration, ["--facts", "Synthetic decision"]),
            (note, ["--content", "Fact: Synthetic decision"]),
        ]:
            with self.subTest(client=module.__name__), patch.object(import_report, "BrainLink") as link:
                first = self.invoke(module, *inputs)
                self.assertEqual(first, self.invoke(module, *inputs))
                self.assertNotEqual(json.loads(first)["source_id"],
                                    json.loads(self.invoke(module, inputs[0], "An edited report"))["source_id"])
                self.assertIsNone(json.loads(json.loads(first)["body"])["coverage_start"])
                link.assert_not_called()

    def test_chatgpt_formats_selection_and_attachments(self):
        def message(role, *parts):
            return {"message": {"author": {"role": role}, "content": {"parts": list(parts)}}}
        selected = {"id": "chosen", "current_node": "answer", "mapping": {
            "question": message("user", "Synthetic question"),
            "answer": {**message("assistant", "Synthetic answer", {"attachment": "excluded"}), "parent": "question"},
            "alt": message("assistant", "Unselected branch"),
        }}
        unselected = {"id": "other", "mapping": {"message": message("user", "Unselected conversation")}}
        with tempfile.TemporaryDirectory() as directory:
            export = Path(directory) / "export.json"
            outputs = []
            for format in ([selected, unselected], {"conversations": [selected, unselected]}):
                export.write_text(json.dumps(format))
                output = self.invoke(chatgpt_import, "--export-file", export, "--conversation-ids", "chosen")
                outputs.append(output)
                self.assertNotIn("excluded", output)
                self.assertNotIn("Unselected", output)
                self.assertIn("Synthetic answer", output)
            self.assertEqual(*outputs)
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                self.invoke(chatgpt_import, "--export-file", export)
            with patch("builtins.input", return_value="-1"), contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                self.invoke(chatgpt_import, "--export-file", export, "--interactive")
            with patch("builtins.input", return_value="bad"), contextlib.redirect_stdout(io.StringIO()), self.assertRaises(ValueError):
                chatgpt_import.select_messages([("c", "n", "user", "Synthetic")])

    def test_claude_cursor_waits_for_verified_success(self):
        with tempfile.TemporaryDirectory() as directory:
            repo = Path(directory)
            cursor = repo / "cursor.json"
            def git(*args):
                return subprocess.check_output(
                    ["git", "-C", directory, "-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", *args],
                    stderr=subprocess.DEVNULL, text=True,
                ).strip()
            git("init", "--quiet")
            git("commit", "--allow-empty", "--quiet", "-m", "Synthetic work")
            args = ["--repository", repo, "--cursor-file", cursor, "--client", "fixture", "--trust", "fixture.pem"]
            with (patch.object(import_report, "read_secret", return_value="synthetic"),
                  patch.object(import_report, "BrainLink") as link):
                self.assertIn("Synthetic work", self.invoke(claude_integration, *args))
                link.assert_not_called()
                link.return_value.request.return_value = b'{"size":0}'
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    self.invoke(claude_integration, *args, "--send")
                self.assertFalse(cursor.exists())

                def receive(action, **payload):
                    self.assertEqual(action, "contribute")
                    body = payload["body"].encode()
                    return json.dumps({
                        "id": "a" * 32, "size": len(body), "sha256": hashlib.sha256(body).hexdigest(), "replayed": False,
                    })
                link.return_value.request.side_effect = receive
                self.invoke(claude_integration, *args, "--send")
                self.assertEqual(json.loads(cursor.read_text())["head"], git("rev-parse", "HEAD"))
                link.reset_mock()
                self.assertEqual(self.invoke(claude_integration, *args, "--send"), "No new commits to report\n")
                link.assert_not_called()

    def test_file_cannot_override_selected_scope(self):
        with tempfile.TemporaryDirectory() as directory:
            report = Path(directory) / "report.json"
            report.write_text('{"project":"unselected","facts":["synthetic"]}')
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                self.invoke(codex_integration, "--report-file", report)

    def test_local_model_draft_requires_separate_submission_and_preserves_source_id(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "context.txt"
            source.write_text("Synthetic input")
            draft_file = Path(directory) / "draft.json"
            args = ["--generate", "--context-file", source, "--model", "fixture", "--provider", "ollama"]
            with (patch.object(local_model, "generate", return_value={"facts": ["Synthesized statement"]}) as generate,
                  patch.object(import_report, "BrainLink") as link):
                draft_file.write_text(self.invoke(local_model, *args))
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    self.invoke(local_model, *args, "--send")
                generate.assert_called_once_with("ollama", None, "fixture", "Synthetic input")
                link.assert_not_called()
            draft = json.loads(draft_file.read_text())
            resumed = json.loads(self.invoke(local_model, "--report-file", draft_file))
            self.assertEqual(resumed["source_id"], draft["source_id"])
            self.assertEqual(json.loads(resumed["body"])["contributor"], "local-ollama")

    def test_local_model_rejects_remote_hosts_redirects_and_malformed_output(self):
        with patch.object(local_model.http.client, "HTTPConnection") as connect:
            with self.assertRaises(ValueError):
                local_model.generate("ollama", "http://example.invalid:11434", "fixture", "Synthetic input")
            connect.assert_not_called()
            response = connect.return_value.getresponse.return_value
            response.status = 307
            with self.assertRaisesRegex(ValueError, "HTTP 307"):
                local_model.generate("ollama", "http://localhost:2000", "fixture", "Synthetic input")
            connect.assert_called_once_with("127.0.0.1", 2000, timeout=120)
            response.read.assert_not_called()
            response.status = 200
            for body in ('{"facts": [], "facts": []}', '{"project": "forbidden"}', 'unstructured', 'x' * 32769):
                with self.subTest(size=len(body)), self.assertRaises(ValueError):
                    response.read.return_value = json.dumps({"response": body}).encode()
                    local_model.generate("ollama", None, "fixture", "Synthetic input")


if __name__ == "__main__":
    unittest.main()
