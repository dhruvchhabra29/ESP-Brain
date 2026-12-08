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
import time
import unittest
from pathlib import Path

from clients.brainlink import BrainLink, BrainLinkError
from clients.mcp_server import Server, serve
from clients.repo_sync import sync


class ClientTest(unittest.TestCase):
    def test_tls_scope_cursor_and_stdio(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            cert, key = root / "fixture.pem", root / "fixture.key"
            subprocess.run([
                "openssl", "req", "-x509", "-newkey", "rsa:2048",
                "-nodes", "-days", "2", "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1",
                "-out", str(cert), "-keyout", str(key),
            ], check=True, capture_output=True)
            # Debug: verify cert
            result = subprocess.run(["openssl", "x509", "-in", str(cert), "-text", "-noout"], capture_output=True, text=True)
            print(f"Cert details:\n{result.stdout}", flush=True)
            token = secrets.token_hex(32)
            saved = {}

            class Handler(http.server.BaseHTTPRequestHandler):
                def log_message(self, *_args):
                    pass

                def do_POST(self):
                    print(f"Server received: {self.path}", flush=True)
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

                def setup(self):
                    print(f"Server setup called", flush=True)
                    super().setup()
                    print(f"Server setup done, connection: {self.connection}", flush=True)

                def handle(self):
                    print(f"Server handle called", flush=True)
                    super().handle()
                    print(f"Server handle done", flush=True)

            with http.server.HTTPServer(("127.0.0.1", 0), Handler) as server:
                # Use the exact same approach as the working manual test
                context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                context.load_cert_chain(cert, key)
                # No options set - use defaults like manual test
                server.socket = context.wrap_socket(server.socket, server_side=True)
                print(f"Server listening on {server.server_address}", flush=True)
                
                thread = threading.Thread(target=server.serve_forever, daemon=True)
                thread.start()
                time.sleep(1.0)  # Allow server to start
                
                # Debug: test direct connection
                import socket
                test_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                test_sock.settimeout(2)
                try:
                    test_sock.connect(server.server_address)
                    print(f"TCP connect OK", flush=True)
                    test_sock.close()
                except Exception as e:
                    print(f"TCP connect failed: {e}", flush=True)
                
                # Debug: test SSL connection
                import ssl as ssl_mod
                test_ctx = ssl_mod.create_default_context(cafile=str(cert))
                test_ctx.minimum_version = ssl_mod.TLSVersion.TLSv1_2
                test_sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                test_sock.settimeout(5)
                try:
                    test_sock.connect(server.server_address)
                    ssl_sock = test_ctx.wrap_socket(test_sock, server_hostname="127.0.0.1")
                    print(f"SSL connect OK", flush=True)
                    ssl_sock.close()
                except Exception as e:
                    print(f"SSL connect failed: {type(e).__name__}: {e}", flush=True)
                try:
                    endpoint = f"https://127.0.0.1:{server.server_port}"
                    link = BrainLink(endpoint, "fixture", token, cert)
                    print("Testing localhost connection...", flush=True)
                    with self.assertRaises((ssl.SSLCertVerificationError, ssl.SSLError)) as cm:
                        BrainLink(endpoint.replace("127.0.0.1", "localhost"), "fixture", token, cert).request(
                            "status", project="fixture"
                        )
                    print(f"Localhost connection failed as expected: {cm.exception}", flush=True)
                    print("Testing valid connection...", flush=True)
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
                    ]
                    inbound = io.BytesIO(b"".join(
                        (json.dumps({"jsonrpc": "2.0", **message}) + "\n").encode() for message in commands
                    ))
                    outbound = io.StringIO()
                    serve(Server(link, "fixture"), inbound, outbound)
                    init, tools, output, denied = [json.loads(line) for line in outbound.getvalue().splitlines()]
                    self.assertEqual(init["result"]["protocolVersion"], "2025-11-25")
                    self.assertEqual(len(tools["result"]["tools"]), 2)
                    self.assertFalse(output["result"]["isError"])
                    self.assertEqual(denied["error"]["code"], -32602)
                finally:
                    server.shutdown()
                    thread.join()


if __name__ == "__main__":
    unittest.main()
