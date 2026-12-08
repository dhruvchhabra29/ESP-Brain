#!/usr/bin/env python3
"""Claude Code contributor tooling for ESP Brain.

This module provides verified integration for Anthropic's Claude Code to submit
reviewed reports to ESP Brain. Claude Code sessions use the standard report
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


CLAUDE_REPORT_TEMPLATE = {
    "contributor": "claude-code",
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
    "access_limitations": ["Claude Code session context only. No external conversation history."],
    "uncertainty": ["Session boundaries may not capture full task context."],
}


def get_git_commit_range(repo_path, after=None):
    """Get commit range for a Claude Code session."""
    def git(*args):
        return subprocess.check_output(
            ["git", "-C", str(repo_path), *args], timeout=8, stderr=subprocess.DEVNULL, text=True
        ).strip()

    head = git("rev-parse", "--verify", "HEAD")
    if after == head:
        return None, head
    if after:
        git("merge-base", "--is-ancestor", after, head)
    revision = f"{after}..{head}" if after else head
    return revision, head


def create_claude_report(args):
    """Create a Claude Code report from command-line arguments or interactive input."""
    report = CLAUDE_REPORT_TEMPLATE.copy()

    report["project"] = args.project
    report["topic"] = args.topic
    report["title"] = args.title or "Claude Code session report"
    report["created_at"] = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

    if args.coverage_start:
        report["coverage_start"] = args.coverage_start
    if args.coverage_end:
        report["coverage_end"] = args.coverage_end

    head = None
    # If repo provided, get git info for evidence
    if args.repository:
        repo_path = Path(args.repository).resolve()
        revision, head = get_git_commit_range(repo_path, args.after)
        if revision:
            commits = subprocess.check_output(
                ["git", "-C", str(repo_path), "log", "-12", "--format=%H%x09%aI%x09%s", revision, "--"],
                timeout=8, stderr=subprocess.DEVNULL, text=True
            ).strip().splitlines()
            commits = [line.split("\t", 2) for line in commits if line]

            if commits:
                dates = [datetime.fromisoformat(entry[1]).astimezone(timezone.utc).date().isoformat() for entry in commits]
                if not report["coverage_start"]:
                    report["coverage_start"] = min(dates)
                if not report["coverage_end"]:
                    report["coverage_end"] = max(dates)

                import hashlib
                report["source_id"] = args.source_id or "claude-" + hashlib.sha256(
                    f"{args.project}:{args.topic}:{args.after or '-'}:{head}".encode()
                ).hexdigest()[:36]

                report["progress"] = [item[2][:180] for item in commits if item[2].strip()]
                report["evidence"] = [item[0] for item in commits]
                report["access_limitations"].append("Local Git commit subjects only. No assistant conversations or diffs.")

                lower = subprocess.check_output(
                    ["git", "-C", str(repo_path), "rev-list", "--count", revision],
                    timeout=8, stderr=subprocess.DEVNULL, text=True
                ).strip()
                if lower and int(lower) > len(commits):
                    raise ValueError("Cursor gap exceeds 12 commits. Submit smaller reviewed ranges.")
                if not args.after:
                    report["access_limitations"].append("Initial snapshot covers at most the latest 12 commits.")
            else:
                return None, None
        else:
            return None, None
    else:
        report["source_id"] = args.source_id or f"claude-{args.session_id or datetime.now(timezone.utc).strftime('%Y%m%d-%H%M%S')}"

    # Parse list fields from command line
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

    return request(report), head if args.repository else None


def submit_report(endpoint, client, trust_file, report_data):
    """Submit the report to ESP Brain."""
    token = read_secret("Claude Code contributor token: ")
    link = BrainLink(endpoint, client, token, trust_file)
    response = link.request("contribute", **report_data)
    return json.loads(response)


def main():
    parser = argparse.ArgumentParser(
        description="Claude Code contributor tooling for ESP Brain",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  # Interactive report creation
  python -m clients.claude_integration --project my-project --topic storage --session-id session-1

  # Submit with Git repository context
  python -m clients.claude_integration --project my-project --topic auth --repository . --after abc123

  # Quick submit with inline fields
  python -m clients.claude_integration --project my-project --topic auth --title "Auth refactor" \
    --facts "Switched to JWT" --decisions "Use RS256" --progress "Updated middleware" \
    --next-steps "Add refresh tokens" --evidence "commit abc123"
        """
    )

    arguments(parser)
    parser.add_argument("--project", required=True, help="Project identifier")
    parser.add_argument("--topic", required=True, help="Topic identifier")
    parser.add_argument("--session-id", default="", help="Claude Code session identifier")
    parser.add_argument("--source-id", help="Explicit source ID (overrides session-id)")
    parser.add_argument("--title", help="Report title")
    parser.add_argument("--coverage-start", help="Coverage start date (YYYY-MM-DD)")
    parser.add_argument("--coverage-end", help="Coverage end date (YYYY-MM-DD)")
    parser.add_argument("--repository", type=Path, help="Git repository path for commit evidence")
    parser.add_argument("--after", help="Git commit cursor (after this commit)")

    for field in LISTS:
        parser.add_argument(f"--{field.replace('_', '-')}", help=f"Comma-separated {field}")

    parser.add_argument("--report-file", type=Path, help="JSON report file to use as base")
    parser.add_argument("--cursor-file", type=Path, help="Write the proposed next cursor after acceptance")
    parser.add_argument("--dry-run", action="store_true", help="Print request without submitting")

    args = parser.parse_args()

    try:
        result = create_claude_report(args)
        if result is None:
            print("No new commits to report")
            return

        report_data, cursor = result

        if args.dry_run:
            print(json.dumps(report_data, ensure_ascii=False, indent=2))
            return

        receipt = submit_report(args.endpoint, args.client, args.trust, report_data)
        print(json.dumps(receipt, ensure_ascii=False))

        if args.cursor_file and cursor:
            with args.cursor_file.open("w") as f:
                f.write(cursor + "\n")

    except (ValueError, BrainLinkError, OSError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Claude Code contribution failed: {error}\n")


if __name__ == "__main__":
    main()