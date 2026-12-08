"""Exercise the scoped client boundary with a synthetic HTTPS fixture."""

import hashlib
import http.server
import io
import json
import secrets
import ssl
import subprocess
import tempfile
import threading
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

from clients.brainlink import BrainLink, BrainLinkError
from clients.mcp_server import Server, serve
from clients.repo_sync import sync


class ClientTest(unittest.TestCase):
    def test_only_explicit_short_rate_limits_retry(self):
        link = BrainLink.__new__(BrainLink)
        link._next_request = 0.0
        link._exchange = Mock(side_effect=[BrainLinkError(429, "1"), BrainLinkError(429, "3"), b"saved"])
        with (patch("clients.brainlink.time.monotonic", return_value=10),
              patch("clients.brainlink.random.uniform", return_value=0.1)):
            self.assertEqual(link.request("contribute", source_id="fixture"), b"saved")
        self.assertEqual(link._exchange.call_count, 3)
        self.assertEqual(link._next_request, 13.1)
        for failure in (BrainLinkError(429, "99"), BrainLinkError(403, "1"), OSError("disconnect")):
            link._exchange = Mock(side_effect=failure)
            with self.assertRaises(type(failure)):
                link.request("contribute", source_id="fixture")
            link._exchange.assert_called_once()

    def test_tls_scope_cursor_and_stdio(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            cert, key = root / "fixture.pem", root / "fixture.key"
            subprocess.run([
                "openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
                "-nodes", "-days", "2", "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1",
                "-out", str(cert), "-keyout", str(key),
            ], check=True, capture_output=True)
            token = secrets.token_hex(32)
            saved = {}

            class Handler(http.server.BaseHTTPRequestHandler):
                def log_message(self, *_args):
                    pass

                def do_POST(self):
                    payload = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                    if self.headers.get("Authorization") != f"Bearer {token}":
                        code, answer = 401, {}
                    elif payload.get("project") != "fixture":
                        code, answer = 403, {}
                    elif self.path == "/v1/contribute":
                        body = payload["body"].encode()
                        digest = hashlib.sha256(body).hexdigest()
                        source = payload["source_id"]
                        code, answer = 200, {"size": len(body), "sha256": digest, "replayed": source in saved}
                        saved[source] = digest
                    else:
                        code, answer = 200, {"project": "fixture"}
                    response = json.dumps(answer).encode()
                    self.send_response(code)
                    self.send_header("Content-Length", str(len(response)))
                    self.end_headers()
                    self.wfile.write(response)

            with http.server.HTTPServer(("127.0.0.1", 0), Handler) as server:
                context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                context.load_cert_chain(cert, key)
                server.socket = context.wrap_socket(server.socket, server_side=True)
                thread = threading.Thread(target=server.serve_forever, daemon=True)
                thread.start()
                try:
                    endpoint = f"https://127.0.0.1:{server.server_port}"
                    link = BrainLink(endpoint, "fixture", token, cert)
                    with self.assertRaises(ssl.SSLCertVerificationError):
                        BrainLink(endpoint.replace("127.0.0.1", "localhost"), "fixture", token, cert).request(
                            "status", project="fixture"
                        )
                    with self.assertRaises(BrainLinkError) as caught:
                        link.request("search", project="another-project")
                    self.assertEqual(caught.exception.status, 403)
                    mismatched = BrainLink(endpoint, "fixture", secrets.token_hex(32), cert)
                    with self.assertRaises(BrainLinkError) as caught:
                        mismatched.request("status", project="fixture")
                    self.assertEqual(caught.exception.status, 401)

                    def git(*args):
                        subprocess.run(["git", "-C", temp, *args], check=True, capture_output=True)

                    git("init")
                    git("-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid",
                        "commit", "--allow-empty", "-m", "Synthetic progress")
                    cursor = root / "cursor.json"
                    self.assertFalse(sync(link, root, "fixture", "fixture", "topic", cursor)["replayed"])
                    self.assertIsNone(sync(link, root, "fixture", "fixture", "topic", cursor))
                    cursor.unlink()
                    self.assertTrue(sync(link, root, "fixture", "fixture", "topic", cursor)["replayed"])
                    self.assertEqual(len(saved), 1)
                    with self.assertRaises(ValueError):
                        sync(link, root, "fixture", "other", "topic", cursor)

                    commands = [
                        {"id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
                        {"method": "notifications/initialized"},
                        {"id": 2, "method": "tools/list"},
                        {"id": 3, "method": "tools/call", "params": {"name": "brain_context", "arguments": {"budget": 512}}},
                        {"id": 4, "method": "tools/call", "params": {
                            "name": "brain_context", "arguments": {"project": "another-project"},
                        }},
                        {"id": 5, "method": "tools/call", "params": {
                            "name": "brain_restore", "arguments": {"topic": "topic"},
                        }},
                        {"id": 6, "method": "tools/call", "params": {"name": "brain_restore"}},
                    ]
                    inbound = io.BytesIO(b"".join(
                        (json.dumps({"jsonrpc": "2.0", **message}) + "\n").encode() for message in commands
                    ))
                    outbound = io.StringIO()
                    serve(Server(link, "fixture"), inbound, outbound)
                    init, tools, output, denied, restored, invalid = [
                        json.loads(line) for line in outbound.getvalue().splitlines()
                    ]
                    self.assertEqual(init["result"]["protocolVersion"], "2025-11-25")
                    self.assertEqual(len(tools["result"]["tools"]), 3)
                    self.assertFalse(output["result"]["isError"])
                    self.assertEqual(denied["error"]["code"], -32602)
                    self.assertFalse(restored["result"]["isError"])
                    self.assertEqual(invalid["error"]["code"], -32602)
                finally:
                    server.shutdown()
                    thread.join()


if __name__ == "__main__":
    unittest.main()
