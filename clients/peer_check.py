"""Verify a synthetic ESP Brain fixture from a second device on its hotspot."""

import argparse
import hashlib
import json
import time
from pathlib import Path

if __package__:
    from .brainlink import BrainLink, BrainLinkError
else:
    from brainlink import BrainLink, BrainLinkError


def check(link, config, timeout, *, restore_only=False):
    project, topic, source = (config[name] for name in ("project", "topic", "source"))
    try:
        link.request("context", project="peer-scope-denied", topic=topic)
    except BrainLinkError as error:
        if error.status != 403:
            raise
    else:
        raise RuntimeError("A request outside the project scope succeeded")
    body = link.request("context", project=project, topic=topic, source_id=source, budget=2048)
    context = json.loads(body)
    if len(body) > 2048 or not any(record["id"] == source for record in context["sources"]):
        raise RuntimeError("The authorized context is missing the fixture")
    checkpoint = link.request("restore", project=project, topic=topic, id=config["checkpoint"])
    if hashlib.sha256(checkpoint).hexdigest() != config["checkpoint_hash"]:
        raise RuntimeError("The restored checkpoint differs from the fixture")
    if checkpoint != body:
        raise RuntimeError("The restored checkpoint does not contain the same context")
    print("Verified TLS, project scope, context and checkpoint.", flush=True)
    if restore_only:
        return
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        time.sleep(1)
        try:
            link.request("restore", project=project, topic=topic, id=config["checkpoint"])
        except BrainLinkError as error:
            if error.status != 401:
                raise
            print("Verified revocation. The peer test passed.", flush=True)
            return
    raise TimeoutError("The owner has not revoked the test credential")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--restore-only", action="store_true",
                        help="Verify context and restore while the owner computer is off")
    args = parser.parse_args()
    config = Path(__file__).with_name("fixture.json")
    with config.open("rb") as handle:
        data = json.load(handle)
    link = BrainLink("https://192.168.4.1", data["client"], data["token"], config.with_name("peer-ca.pem"))
    check(link, data, args.timeout, restore_only=args.restore_only)


if __name__ == "__main__":
    main()
