#!/usr/bin/env python3
"""ChatGPT import tooling for ESP Brain.

This module provides reviewed import of ChatGPT conversation exports.
Users must explicitly select messages to include and review the generated report.
"""

import argparse
import json
import sys
from datetime import datetime, timezone
from pathlib import Path

try:
    from .report import request, MAX_REPORT, FIELDS, LISTS
    from .brainlink import BrainLink, BrainLinkError, arguments
    from .private_input import read_secret
except ImportError:
    from report import request, MAX_REPORT, FIELDS, LISTS
    from brainlink import BrainLink, BrainLinkError, arguments
    from private_input import read_secret


CHATGPT_REPORT_TEMPLATE = {
    "contributor": "chatgpt-import",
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
    "access_limitations": [
        "Manually selected ChatGPT messages only. Full conversation history not included.",
        "Export format depends on ChatGPT's data export structure at time of export."
    ],
    "uncertainty": [
        "Selected messages may not capture full context.",
        "ChatGPT export timestamps may not align with actual session times."
    ],
}


def parse_chatgpt_export(export_path, selection=None):
    """Parse a ChatGPT data export and optionally filter by selection."""
    with open(export_path, "r") as f:
        data = json.load(f)

    # ChatGPT exports typically have a "conversations" array
    conversations = data.get("conversations", [])

    if selection:
        # Selection is a list of conversation IDs or indices
        if isinstance(selection[0], int):
            conversations = [conversations[i] for i in selection if i < len(conversations)]
        else:
            conversations = [c for c in conversations if c.get("id") in selection]

    messages = []
    for conv in conversations:
        mapping = conv.get("mapping", {})
        for msg_id, msg_data in mapping.items():
            message = msg_data.get("message")
            if message and message.get("content", {}).get("parts"):
                role = message.get("author", {}).get("role", "unknown")
                content = " ".join(message["content"]["parts"])
                create_time = message.get("create_time")
                messages.append({
                    "role": role,
                    "content": content,
                    "create_time": create_time,
                    "conversation_id": conv.get("id"),
                    "conversation_title": conv.get("title", "Untitled"),
                })

    return messages


def create_chatgpt_report(args, messages):
    """Create a report from selected ChatGPT messages."""
    report = CHATGPT_REPORT_TEMPLATE.copy()

    report["project"] = args.project
    report["topic"] = args.topic
    report["title"] = args.title or "ChatGPT conversation import"
    report["source_id"] = args.source_id or f"chatgpt-{datetime.now(timezone.utc).strftime('%Y%m%d-%H%M%S')}"
    report["created_at"] = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")

    if args.coverage_start:
        report["coverage_start"] = args.coverage_start
    if args.coverage_end:
        report["coverage_end"] = args.coverage_end

    # Extract facts, decisions, progress from messages
    # This is a simple heuristic - user should review and edit
    facts = []
    decisions = []
    progress = []
    next_steps = []
    questions = []
    evidence = []

    for msg in messages:
        content = msg["content"]
        role = msg["role"]

        if role == "assistant":
            # Assistant messages often contain facts, decisions, progress
            if any(kw in content.lower() for kw in ["decided", "decision", "choose", "selected"]):
                decisions.append(content[:500])
            elif any(kw in content.lower() for kw in ["completed", "finished", "done", "implemented"]):
                progress.append(content[:500])
            elif any(kw in content.lower() for kw in ["next", "todo", "should", "will need"]):
                next_steps.append(content[:500])
            elif any(kw in content.lower() for kw in ["fact", "note that", "important", "key point"]):
                facts.append(content[:500])
            else:
                facts.append(content[:500])
        elif role == "user":
            questions.append(content[:500])

        evidence.append(f"chatgpt:{msg['conversation_id']}:{msg.get('create_time', 'unknown')}")

    # Limit list lengths
    for key, values in [("facts", facts), ("decisions", decisions), ("progress", progress),
                        ("next_steps", next_steps), ("questions", questions), ("evidence", evidence)]:
        report[key] = values[:24]  # Max 24 items per list

    # Parse additional list fields from command line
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


def interactive_selection(messages):
    """Interactively select messages to include."""
    print(f"\nFound {len(messages)} messages. Select messages to include:")
    print("Enter indices (comma-separated), 'all', or 'none':")
    for i, msg in enumerate(messages):
        preview = msg["content"][:100].replace("\n", " ")
        print(f"  [{i}] {msg['role']}: {preview}...")

    choice = input("Selection: ").strip()
    if choice.lower() == "all":
        return list(range(len(messages)))
    elif choice.lower() == "none":
        return []
    else:
        try:
            return [int(x.strip()) for x in choice.split(",")]
        except ValueError:
            print("Invalid selection, using all messages")
            return list(range(len(messages)))


def submit_report(endpoint, client, trust_file, report_data):
    """Submit the report to ESP Brain."""
    token = read_secret("ChatGPT import contributor token: ")
    link = BrainLink(endpoint, client, token, trust_file)
    response = link.request("contribute", **report_data)
    return json.loads(response)


def main():
    parser = argparse.ArgumentParser(
        description="ChatGPT import tooling for ESP Brain",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  # Import from ChatGPT export with interactive selection
  python -m clients.chatgpt_import --project my-project --topic research \
    --export-file chatgpt_export.json --interactive

  # Import specific conversations by ID
  python -m clients.chatgpt_import --project my-project --topic research \
    --export-file chatgpt_export.json --conversation-ids conv1 conv2

  # Preview report without submitting
  python -m clients.chatgpt_import --project my-project --topic research \
    --export-file chatgpt_export.json --dry-run
        """
    )

    arguments(parser)
    parser.add_argument("--project", required=True, help="Project identifier")
    parser.add_argument("--topic", required=True, help="Topic identifier")
    parser.add_argument("--export-file", type=Path, required=True, help="ChatGPT data export JSON file")
    parser.add_argument("--source-id", help="Explicit source ID")
    parser.add_argument("--title", help="Report title")
    parser.add_argument("--coverage-start", help="Coverage start date (YYYY-MM-DD)")
    parser.add_argument("--coverage-end", help="Coverage end date (YYYY-MM-DD)")
    parser.add_argument("--conversation-ids", nargs="+", help="Specific conversation IDs to import")
    parser.add_argument("--interactive", action="store_true", help="Interactively select messages")
    parser.add_argument("--report-file", type=Path, help="Base JSON report file to merge with")
    parser.add_argument("--dry-run", action="store_true", help="Print request without submitting")

    for field in LISTS:
        parser.add_argument(f"--{field.replace('_', '-')}", help=f"Comma-separated {field}")

    args = parser.parse_args()

    try:
        messages = parse_chatgpt_export(args.export_file, args.conversation_ids)

        if args.interactive:
            selected_indices = interactive_selection(messages)
            messages = [messages[i] for i in selected_indices]

        if not messages:
            print("No messages selected")
            return

        report_data = create_chatgpt_report(args, messages)

        if args.dry_run:
            print(json.dumps(report_data, ensure_ascii=False, indent=2))
            return

        receipt = submit_report(args.endpoint, args.client, args.trust, report_data)
        print(json.dumps(receipt, ensure_ascii=False))

    except (ValueError, BrainLinkError, OSError, json.JSONDecodeError) as error:
        parser.exit(1, f"ChatGPT import failed: {error}\n")


if __name__ == "__main__":
    main()