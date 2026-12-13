"""Submit an explicitly selected repository report and advance its cursor after receipt."""

import argparse
import hashlib
import http.client
import json
import os
import tempfile
from pathlib import Path

try:
    from .brainlink import BrainLink, BrainLinkError, arguments
    from .private_input import read_secret
    from .report import repository_report
except ImportError:
    from brainlink import BrainLink, BrainLinkError, arguments
    from private_input import read_secret
    from report import repository_report


def sync(link, repo, contributor, project, topic, cursor):
    scope = {"repository": str(repo.resolve()), "contributor": contributor, "project": project, "topic": topic}
    if cursor.is_file():
        with cursor.open("rb") as handle:
            previous = json.loads(handle.read(8193))
        if previous.get("scope") != scope:
            raise ValueError("Cursor belongs to a different repository or scope")
        after = previous["head"]
    else:
        after = None
    result = repository_report(repo, contributor, project, topic, after)
    if result is None:
        return None
    payload, head = result
    receipt = json.loads(link.request("contribute", **payload))
    if (receipt.get("sha256") != hashlib.sha256(payload["body"].encode()).hexdigest()
            or receipt.get("size") != len(payload["body"].encode())):
        raise ValueError("Device returned a different contribution receipt")
    staged = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", dir=cursor.parent, delete=False) as handle:
            staged = Path(handle.name)
            json.dump({"head": head, "scope": scope}, handle)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(staged, cursor)
    finally:
        if staged:
            staged.unlink(missing_ok=True)
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    arguments(parser)
    parser.add_argument("--project", required=True)
    parser.add_argument("--topic", required=True)
    parser.add_argument("--cursor", type=Path, required=True)
    parser.add_argument("--send", action="store_true", required=True,
                        help="Approve submission of local Git commit subjects to the selected ESP Brain")
    parser.add_argument("repository", type=Path)
    args = parser.parse_args()
    try:
        link = BrainLink(args.endpoint, args.client, read_secret("Contributor token: "), args.trust)
        receipt = sync(link, args.repository, args.client, args.project, args.topic, args.cursor)
    except (ValueError, OSError, BrainLinkError, http.client.HTTPException) as error:
        parser.exit(1, f"Repository contribution failed: {error}\n")
    print(json.dumps(receipt) if receipt else "No new commits")


if __name__ == "__main__":
    main()
