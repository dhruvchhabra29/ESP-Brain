#!/usr/bin/env python3
"""Codex contributor tooling for ESP Brain.

This module provides verified integration for OpenAI Codex to submit
reviewed reports to ESP Brain. Codex sessions use the standard report
format and the scoped REST client.
"""

import argparse
import json
import os
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path

try:
    from .report import request, MAX_REPORT, FIELDS, LISTS
    from .brainlink import BrainLink, BrainLinkError, arguments, IDENTIFIER, TOKEN
    from .private_input import read_secret
except ImportError:
    from report import request, MAX_REPORT, FIELDS, LISTS
    from brainlink import BrainLink, BrainLinkError, arguments, IDENTIFIER, TOKEN
    from private_input import read_secret


CODEX_REPORT_TEMPLATE = {
    "contributor": "codex",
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
    "access_limitations": ["Codex session context only. No external conversation history."],
    "uncertainty": ["Session boundaries may not capture full task context."],
}


def generate_source_id(project, topic, session_id):
    """Generate a stable source ID for a Codex session."""
    import hashlib
    content = f"codex:{project}:{topic}:{session_id}"
    return "codex-" + hashlib.sha256(content.encode()).hexdigest()[:32]


def create_codex_report(args):
    """Create a Codex report from command-line arguments or interactive input."""
    report = CODEX_REPORT_TEMPLATE.copy()

    report["project"] = args.project
    report["topic"] = args.topic
    report["title"] = args.title or "Codex session report"
    report["source_id"] = args.source_id or generate_source_id(args.project, args.topic, args.session_id)
    report["created_at"] = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

    if args.coverage_start:
        report["coverage_start"] = args.coverage_start
    if args.coverage_end:
        report["coverage_end"] = args.coverage_end

    # Parse list fields
    for field in LISTS:
        values = getattr(args, field, None)
        if values:
            report[field] = [v.strip() for v in values.split(",") if v.strip()]

    # If report file provided, load and merge
    if args.report_file:
        with open(args.report_file, "r") as f:
            file_report = json.load(f)
        for key in FIELDS:
            if key in file_report and file_report[key]:
                report[key] = file_report[key]

    return request(report)


def submit_report(endpoint, client, trust_file, report_data):
    """Submit the report to ESP Brain."""
    token = read_secret("Codex contributor token: ")
    link = BrainLink(endpoint, client, token, trust_file)
    response = link.request("contribute", **report_data)
    return json.loads(response)


def main():
    parser = argparse.ArgumentParser(
        description="Codex contributor tooling for ESP Brain",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  # Interactive report creation
  python -m clients.codex_integration --project my-project --topic storage --session-id session-1

  # Submit a pre-prepared report file
  python -m clients.codex_integration --project my-project --topic storage --report-file codex_report.json

  # Quick submit with inline fields
  python -m clients.codex_integration --project my-project --topic auth --title "Auth refactor" \
    --facts "Switched to JWT" --decisions "Use RS256" --progress "Updated middleware" \
    --next-steps "Add refresh tokens" --evidence "commit abc123"
        """
    )

    arguments(parser)
    parser.add_argument("--project", required=True, help="Project identifier")
    parser.add_argument("--topic", required=True, help="Topic identifier")
    parser.add_argument("--session-id", default="", help="Codex session identifier for source ID")
    parser.add_argument("--source-id", help="Explicit source ID (overrides session-id)")
    parser.add_argument("--title", help="Report title")
    parser.add_argument("--coverage-start", help="Coverage start date (YYYY-MM-DD)")
    parser.add_argument("--coverage-end", help="Coverage end date (YYYY-MM-DD)")

    for field in LISTS:
        parser.add_argument(f"--{field.replace('_', '-')}", help=f"Comma-separated {field}")

    parser.add_argument("--report-file", type=Path, help="JSON report file to use as base")
    parser.add_argument("--dry-run", action="store_true", help="Print request without submitting")

    args = parser.parse_args()

    try:
        report_data = create_codex_report(args)

        if args.dry_run:
            print(json.dumps(report_data, ensure_ascii=False, indent=2))
            return

        receipt = submit_report(args.endpoint, args.client, args.trust, report_data)
        print(json.dumps(receipt, ensure_ascii=False))

    except (ValueError, BrainLinkError, OSError) as error:
        parser.exit(1, f"Codex contribution failed: {error}\n")


if __name__ == "__main__":
    main()