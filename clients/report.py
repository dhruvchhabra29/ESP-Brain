"""Prepare a portable BrainSync request from an explicitly selected local report."""

import argparse
import hashlib
import json
import re
import subprocess
from datetime import datetime, timezone
from pathlib import Path

try:
    from .brainlink import IDENTIFIER
except ImportError:
    from brainlink import IDENTIFIER


MAX_REPORT = 8192
FIELDS = (
    "contributor", "source_id", "created_at", "coverage_start", "coverage_end", "project", "topic",
    "title", "facts", "decisions", "progress", "next_steps", "questions", "evidence",
    "access_limitations", "uncertainty",
)
LISTS = FIELDS[8:]


def request(report):
    if set(report) != set(FIELDS) or any(
        not isinstance(report[key], str) or not IDENTIFIER.fullmatch(report[key])
        for key in ("contributor", "source_id", "project", "topic")
    ):
        raise ValueError("Report fields and identifiers are invalid")
    dates = [report[key] for key in ("coverage_start", "coverage_end")]
    for date in dates:
        if date is not None:
            if not isinstance(date, str) or not re.fullmatch(r"[0-9]{4}-[0-9]{2}-[0-9]{2}", date):
                raise ValueError("Coverage dates must use YYYY-MM-DD")
            datetime.fromisoformat(date + "T00:00:00")
    if all(dates) and dates[0] > dates[1]:
        raise ValueError("Coverage ends before it begins")
    created = report["created_at"]
    if created is not None and (
        not isinstance(created, str) or len(created) != 20 or not created.endswith("Z")
        or datetime.strptime(created, "%Y-%m-%dT%H:%M:%SZ").strftime("%Y-%m-%dT%H:%M:%SZ") != created
    ):
        raise ValueError("Use an explicit UTC creation timestamp")
    title = report["title"]
    if not isinstance(title, str) or not 0 < len(title.encode()) <= 120 or any(ord(c) < 32 for c in title):
        raise ValueError("Invalid report title")
    for key in LISTS:
        values = report[key]
        if (not isinstance(values, list) or len(values) > 24 or any(
            not isinstance(value, str) or not value.strip() or len(value.encode()) > 768 for value in values
        )):
            raise ValueError(f"Invalid entries in {key}")
    if not any(report[key] for key in ("facts", "decisions", "progress", "next_steps", "questions")):
        raise ValueError("Report has no substantive information")
    body = json.dumps({"schema_version": 1, **report}, separators=(",", ":"), ensure_ascii=False)
    if len(body.encode()) > MAX_REPORT:
        raise ValueError("Selected report exceeds the device storage limit")
    output = {key: report[key] for key in ("project", "topic", "source_id", "title")}
    output["body"] = body
    if created:
        output["created_at"] = created
    if dates[1]:
        output["evidence_date"] = dates[1]
    return output


def repository_report(repo, contributor, project, topic, after):
    if after and not (len(after) in (40, 64) and all(char in "0123456789abcdef" for char in after)):
        raise ValueError("Cursor must be a complete Git object ID")
    def git(*args):
        return subprocess.check_output(
            ["git", "-C", str(repo), *args], timeout=8, stderr=subprocess.DEVNULL, text=True
        ).strip()
    head = git("rev-parse", "--verify", "HEAD")
    if after == head:
        return None
    if after:
        git("merge-base", "--is-ancestor", after, head)
    revision = f"{after}..{head}" if after else head
    commits = git("log", "-12", "--format=%H%x09%aI%x09%s", revision, "--").splitlines()
    commits = [line.split("\t", 2) for line in commits]
    if not commits:
        return None
    dates = [datetime.fromisoformat(entry[1]).astimezone(timezone.utc).date().isoformat() for entry in commits]
    at = datetime.fromisoformat(git("show", "-s", "--format=%cI", head)).astimezone(timezone.utc)
    report = {
        "contributor": contributor,
        "source_id": "git-" + hashlib.sha256(f"{project}:{topic}:{after or '-'}:{head}".encode()).hexdigest()[:40],
        "created_at": at.strftime("%Y-%m-%dT%H:%M:%SZ"),
        "coverage_start": min(dates), "coverage_end": max(dates),
        "project": project, "topic": topic, "title": "Repository activity",
    }
    report.update({key: [] for key in LISTS})
    report["progress"] = [item[2][:180] for item in commits if item[2].strip()]
    report["evidence"] = [item[0] for item in commits]
    lower = git("rev-list", "--count", revision) if after else None
    report["access_limitations"] = ["Local Git commit subjects only. No assistant conversations or diffs."]
    if lower and int(lower) > len(commits):
        raise ValueError("Cursor gap exceeds 12 commits. Submit smaller reviewed ranges.")
    if not after:
        report["access_limitations"].append("Initial snapshot covers at most the latest 12 commits.")
    report["uncertainty"] = ["Commit subjects are reported activity and do not verify builds or project status."]
    return request(report), head


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="mode", required=True)
    manual = commands.add_parser("manual")
    manual.add_argument("report", type=Path)
    repo = commands.add_parser("repo")
    repo.add_argument("directory", type=Path)
    for name in ("contributor", "project", "topic"):
        repo.add_argument(f"--{name}", required=True)
    repo.add_argument("--after")
    repo.add_argument("--cursor-file", type=Path, help="Write the proposed next cursor for use after acceptance")
    args = parser.parse_args()
    try:
        if args.mode == "manual":
            with args.report.open("rb") as handle:
                data = handle.read(32769)
            if len(data) > 32768:
                raise ValueError("Input exceeds 32 KiB")
            output = request(json.loads(data))
        else:
            result = repository_report(args.directory, args.contributor, args.project, args.topic, args.after)
            if result is None:
                return
            output, cursor = result
            if args.cursor_file:
                with args.cursor_file.open("x") as handle:
                    handle.write(cursor + "\n")
        print(json.dumps(output, ensure_ascii=False))
    except (TypeError, ValueError, OSError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Report generation failed: {error}\n")


if __name__ == "__main__":
    main()
