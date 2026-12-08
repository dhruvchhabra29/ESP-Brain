"""Prepare a reviewed Claude Code report with optional local Git evidence."""

import json
import os
import subprocess
import tempfile
from pathlib import Path

if __package__:
    from .import_report import REPORT_ERRORS, deliver, from_inputs, json_file, parser_for, stable_request
    from .report import repository_report
else:
    from import_report import REPORT_ERRORS, deliver, from_inputs, json_file, parser_for, stable_request
    from report import repository_report


def write_cursor(path, cursor):
    staged = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", dir=path.parent, delete=False) as output:
            staged = Path(output.name)
            json.dump(cursor, output)
            output.flush()
            os.fsync(output.fileno())
        staged.replace(path)
    finally:
        if staged is not None:
            staged.unlink(missing_ok=True)


def create_claude_report(args):
    initial, cursor = {}, None
    if args.repository:
        path = args.repository.resolve()
        scope = {
            "repository": str(path), "project": args.project, "topic": args.topic, "client": args.client,
        }
        after = args.after
        if not after and args.cursor_file and args.cursor_file.exists():
            previous = json_file(args.cursor_file, 8192)
            if not isinstance(previous, dict) or previous.get("scope") != scope or not isinstance(previous.get("head"), str):
                raise ValueError("Cursor belongs to a different repository or scope")
            after = previous["head"]
        result = repository_report(path, "claude-code", args.project, args.topic, after)
        if result is None:
            return None, None
        payload, head = result
        initial = json.loads(payload["body"])
        initial.pop("schema_version")
        initial.pop("source_id")
        cursor = {"scope": scope, "head": head}
    report = from_inputs(
        args, "claude-code", "Claude Code session report",
        "Only the supplied Claude Code report was imported.",
        "The selected report may omit parts of the task.", initial,
    )
    return stable_request(report, "claude", args.session_id), cursor


def main():
    parser = parser_for(__doc__)
    parser.add_argument("--session-id")
    parser.add_argument("--repository", type=Path)
    parser.add_argument("--after", help="Full Git commit ID")
    parser.add_argument("--cursor-file", type=Path)
    args = parser.parse_args()
    if not args.repository and (args.after or args.cursor_file):
        parser.error("--after and --cursor-file require --repository")
    try:
        payload, cursor = create_claude_report(args)
        if payload is None:
            print("No new commits to report")
            return
        receipt = deliver(args, payload)
        if receipt and args.cursor_file and cursor:
            write_cursor(args.cursor_file, cursor)
    except (REPORT_ERRORS + (subprocess.SubprocessError,)) as error:
        parser.exit(1, f"Claude Code contribution failed: {error}\n")


if __name__ == "__main__":
    main()
