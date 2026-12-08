"""Scoped HTTPS client for ESP Brain, with explicit report submission."""

import argparse
import http.client
import json
import random
import re
import ssl
import sys
import time
from pathlib import Path
from urllib.parse import urlsplit

if __package__:
    from .private_input import read_secret
else:
    from private_input import read_secret


ACTIONS = frozenset({"status", "context", "search", "read", "meta", "contribute", "checkpoint", "restore", "cache"})
IDENTIFIER = re.compile(r"[a-z0-9][a-z0-9_-]{0,47}\Z")
TOKEN = re.compile(r"[0-9a-f]{64}\Z")
RESPONSE_LIMIT = 8192
REQUEST_LIMIT = 18432


class BrainLinkError(RuntimeError):
    def __init__(self, status, retry_after=None):
        super().__init__(f"ESP Brain returned HTTP {status}")
        self.status = status
        self.retry_after = retry_after


class BrainLink:
    def __init__(self, endpoint, client, token, trust_file):
        host = urlsplit(endpoint)
        if (host.scheme != "https" or not host.hostname or host.path not in {"", "/"}
                or host.username is not None or host.password is not None or host.query or host.fragment
                or not IDENTIFIER.fullmatch(client) or not TOKEN.fullmatch(token)):
            raise ValueError("Invalid HTTPS endpoint or client credential format")
        self._address = host.hostname, host.port or 443
        self._context = ssl.create_default_context(cafile=str(trust_file))
        self._context.minimum_version = ssl.TLSVersion.TLSv1_2
        self._headers = {
            "Content-Type": "application/json", "X-Brain-Client": client,
            "Authorization": f"Bearer {token}",
        }
        self._next_request = 0.0

    def request(self, action, **parameters):
        if action not in ACTIONS:
            raise ValueError("Unknown BrainLink action")
        body = json.dumps(parameters, ensure_ascii=False, separators=(",", ":")).encode()
        if len(body) > REQUEST_LIMIT:
            raise ValueError("Request exceeds the device body limit")
        for remaining in (2, 1, 0):
            try:
                return self._exchange(action, body)
            except BrainLinkError as error:
                delay = error.retry_after
                if error.status != 429 or not remaining or not delay or not re.fullmatch(r"[1-5]", delay):
                    raise
                # Split simultaneous client retries while respecting the device's delay.
                self._next_request = max(self._next_request, time.monotonic() + int(delay) + random.uniform(0.0, 0.25))

    def _exchange(self, action, body):
        time.sleep(max(0.0, self._next_request - time.monotonic()))
        connection = http.client.HTTPSConnection(*self._address, context=self._context, timeout=12)
        try:
            connection.request("POST", f"/v1/{action}", body, self._headers)
            response = connection.getresponse()
            if response.status != 200:
                raise BrainLinkError(response.status, response.getheader("Retry-After"))
            data = response.read(RESPONSE_LIMIT + 1)
            if len(data) > RESPONSE_LIMIT:
                raise ValueError("Response exceeds the device limit")
            return data
        finally:
            self._next_request = time.monotonic() + 0.21
            connection.close()


def arguments(parser):
    parser.add_argument("--endpoint", default="https://192.168.4.1")
    parser.add_argument("--trust", type=Path, required=True, help="PEM certificate or trusted issuer")
    parser.add_argument("--client", required=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    arguments(parser)
    parser.add_argument("action", choices=sorted(ACTIONS))
    parser.add_argument("request", type=Path, help="JSON request file or - for stdin")
    args = parser.parse_args()
    try:
        if args.request == Path("-"):
            request = sys.stdin.buffer.read(REQUEST_LIMIT + 1)
        else:
            with args.request.open("rb") as handle:
                request = handle.read(REQUEST_LIMIT + 1)
        if len(request) > REQUEST_LIMIT:
            raise ValueError("Request exceeds the device limit")
        parameters = json.loads(request)
        if not isinstance(parameters, dict):
            raise ValueError("Expected a JSON object")
        client = BrainLink(args.endpoint, args.client, read_secret("Client token: "), args.trust)
        sys.stdout.buffer.write(client.request(args.action, **parameters))
    except (BrainLinkError, ValueError, OSError, http.client.HTTPException) as error:
        message = str(error) if isinstance(error, BrainLinkError) else "Check the request, certificate and connection."
        parser.exit(1, f"{message}\n")


if __name__ == "__main__":
    main()
