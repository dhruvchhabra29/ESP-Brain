#!/usr/bin/env python3
"""Quick manual notes tooling for ESP Brain.

This module provides a simplified interface for creating manual notes
and reports without the full report template complexity.
"""

import argparse
import json
import sys
from datetime import datetime, timezone
from pathlib import Path

try:
    from .report import request, MAX_REPORT, FIELDS, LISTS, IDENTIFIER
    from .brainlink import BrainLink, BrainLinkError, arguments
    from .private_input import read_secret
except ImportError:
    from report import request, MAX_REPORT, FIELDS, LISTS, IDENTIFIER
    from brainlink import BrainLink, BrainLinkError, arguments
    from private_input import read_secret


NOTE_TEMPLATE = {
    "contributor": "manual",
    "source_id": "",
    "created_at": "",
    "coverage_start": "",
    "coverage_end": "",
    "project": "",
    "topic": "",
    "title": "",
    "facts": [],
    "decisions": [],
    "progress": [],
    "next_steps": [],
    "questions": [],
    "evidence": [],
    "access_limitations": ["Manually entered note. No automated context capture."],
    "uncertainty": ["Note reflects author's understanding at time of writing."],
}


def create_note(args):
    """Create a note from command-line arguments or stdin."""
    note = NOTE_TEMPLATE.copy()

    note["project"] = args.project
    note["topic"] = args.topic
    note["title"] = args.title or "Manual note"
    note["source_id"] = args.source_id or f"note-{datetime.now(timezone.utc).strftime('%Y%m%d-%H%M%S')}"
    note["created_at"] = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

    if args.coverage_start:
        note["coverage_start"] = args.coverage_start
    if args.coverage_end:
        note["coverage_end"] = args.coverage_end

    # Content from stdin or arguments
    content = ""
    if args.stdin:
        content = sys.stdin.read()
    elif args.content:
        content = args.content
    elif args.file:
        with open(args.file, "r") as f:
            content = f.read()

    if content:
        # Simple heuristic: split by lines, categorize
        lines = [line.strip() for line in content.split("\n") if line.strip()]
        for line in lines:
            lower = line.lower()
            if lower.startswith(("fact:", "facts:")):
                note["facts"].append(line.split(":", 1)[1].strip())
            elif lower.startswith(("decision:", "decisions:")):
                note["decisions"].append(line.split(":", 1)[1].strip())
            elif lower.startswith(("progress:", "done:", "completed:")):
                note["progress"].append(line.split(":", 1)[1].strip())
            elif lower.startswith(("next:", "todo:", "next steps:")):
                note["next_steps"].append(line.split(":", 1)[1].strip())
            elif lower.startswith(("question:", "questions:")):
                note["questions"].append(line.split(":", 1)[1].strip())
            elif lower.startswith(("evidence:", "ref:", "reference:")):
                note["evidence"].append(line.split(":", 1)[1].strip())
            else:
                note["facts"].append(line)

    # Limit list lengths
    for field in LISTS:
        note[field] = note[field][:24]

    # Parse additional list fields from command line
    for field in LISTS:
        values = getattr(args, field, None)
        if values:
            note[field] = [v.strip() for v in values.split(",") if v.strip()]

    # If report file provided, load and merge
    if args.report_file:
        with open(args.report_file, "r") as f:
            file_report = json.load(f)
        for key in FIELDS:
            if key in file_report and file_report[key]:
                note[key] = file_report[key]

    return request(note)


def submit_report(endpoint, client, trust_file, report_data):
    """Submit the report to ESP Brain."""
    token = read_secret("Manual note contributor token: ")
    link = BrainLink(endpoint, client, token, trust_file)
    response = link.request("contribute", **report_data)
    return json.loads(response)


def main():
    parser = argparse.ArgumentParser(
        description="Quick manual notes for ESP Brain",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  # Quick note from command line
  python -m clients.note --project my-project --topic storage --title "Backup strategy" \
    --content "Fact: Daily snapshots at 2AM. Decision: Use incremental. Next: Test restore."

  # Note from file with prefixes
  python -m clients.note --project my-project --topic auth --file session_notes.txt

  # Note from stdin
  echo "Fact: Server uses port 8080. Decision: Keep as is." | python -m clients.note --project my-project --topic config --stdin

  # Preview without submitting
  python -m clients.note --project my-project --topic research --title "Finding" --content "Fact: X works" --dry-run
        """
    )

    arguments(parser)
    parser.add_argument("--project", required=True, help="Project identifier")
    parser.add_argument("--topic", required=True, help="Topic identifier")
    parser.add_argument("--source-id", help="Explicit source ID")
    parser.add_argument("--title", help="Note title")
    parser.add_argument("--coverage-start", help="Coverage start date (YYYY-MM-DD)")
    parser.add_argument("--coverage-end", help="Coverage end date (YYYY-MM-DD)")

    content_group = parser.add_mutually_exclusive_group()
    content_group.add_argument("--content", help="Note content (single string)")
    content_group.add_argument("--file", type=Path, help="Note content file")
    content_group.add_argument("--stdin", action="store_true", help="Read content from stdin")

    for field in LISTS:
        parser.add_argument(f"--{field.replace('_', '-')}", help=f"Comma-separated {field}")

    parser.add_argument("--report-file", type=Path, help="Base JSON report file to merge with")
    parser.add_argument("--dry-run", action="store_true", help="Print request without submitting")

    args = parser.parse_args()

    try:
        report_data = create_note(args)

        if args.dry_run:
            print(json.dumps(report_data, ensure_ascii=False, indent=2))
            return

        receipt = submit_report(args.endpoint, args.client, args.trust, report_data)
        print(json.dumps(receipt, ensure_ascii=False))

    except (ValueError, BrainLinkError, OSError) as error:
        parser.exit(1, f"Manual note failed: {error}\n")


if __name__ == "__main__":
    main()