"""Prepare a reviewed report from explicitly supplied notes."""

import sys
from pathlib import Path

if __package__:
    from .import_report import REPORT_ERRORS, deliver, from_inputs, input_bytes, parser_for, stable_request
else:
    from import_report import REPORT_ERRORS, deliver, from_inputs, input_bytes, parser_for, stable_request


PREFIXES = {
    "fact": "facts", "facts": "facts", "decision": "decisions", "decisions": "decisions",
    "progress": "progress", "done": "progress", "completed": "progress", "next": "next_steps",
    "todo": "next_steps", "next steps": "next_steps", "question": "questions", "questions": "questions",
    "evidence": "evidence", "ref": "evidence", "reference": "evidence",
}


def create_note(args):
    content = args.content or ""
    if args.stdin:
        content = input_bytes(sys.stdin.buffer).decode("utf-8")
    elif args.file:
        with args.file.open("rb") as source:
            content = input_bytes(source).decode("utf-8")
    initial = {}
    for line in content.splitlines():
        line = line.strip()
        name, _, value = line.partition(":")
        field = PREFIXES.get(name.lower(), "facts")
        text = value.strip() if name.lower() in PREFIXES else line
        if text:
            initial.setdefault(field, []).append(text)
    report = from_inputs(
        args, "manual", "Manual note", "Only the supplied note was imported.",
        "This note reflects the author's understanding.", initial,
    )
    return stable_request(report, "note")


def main():
    parser = parser_for(__doc__)
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--content")
    source.add_argument("--file", type=Path)
    source.add_argument("--stdin", action="store_true")
    args = parser.parse_args()
    try:
        deliver(args, create_note(args))
    except REPORT_ERRORS as error:
        parser.exit(1, f"Manual note failed: {error}\n")


if __name__ == "__main__":
    main()
