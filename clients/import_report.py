"""Shared input and submission rules for reviewed assistant reports."""

import argparse
import hashlib
import http.client
import json
import re
from pathlib import Path

if __package__:
    from .brainlink import BrainLink, BrainLinkError
    from .private_input import read_secret
    from .report import FIELDS, LISTS, request
else:
    from brainlink import BrainLink, BrainLinkError
    from private_input import read_secret
    from report import FIELDS, LISTS, request


INPUT_LIMIT = 32 * 1024
REPORT_ERRORS = (ValueError, OSError, BrainLinkError, http.client.HTTPException)


def input_bytes(stream, limit=INPUT_LIMIT):
    payload = stream.read(limit + 1)
    if len(payload) > limit:
        raise ValueError(f"Selected input exceeds {limit} bytes")
    return payload


def json_file(path, limit=INPUT_LIMIT):
    with path.open("rb") as source:
        return json.loads(input_bytes(source, limit))


def parser_for(description):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--project", required=True)
    parser.add_argument("--topic", required=True)
    parser.add_argument("--source-id", help="Supply a fixed ID for an immutable report")
    parser.add_argument("--title")
    parser.add_argument("--coverage-start")
    parser.add_argument("--coverage-end")
    for field in LISTS:
        parser.add_argument(f"--{field.replace('_', '-')}", help=f"Comma-separated {field}")
    parser.add_argument("--report-file", type=Path, help="Merge fields from a reviewed JSON report")
    parser.add_argument("--endpoint", default="https://192.168.4.1")
    parser.add_argument("--client")
    parser.add_argument("--trust", type=Path, help="TLS certificate or trusted issuer")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--dry-run", action="store_true", help="Print a local preview (default)")
    mode.add_argument("--send", action="store_true", help="Submit a reviewed report to ESP Brain")
    return parser


def from_inputs(args, contributor, title, limitations, uncertainty, initial=None):
    report = dict.fromkeys(FIELDS)
    report.update({field: [] for field in LISTS})
    report.update(
        contributor=contributor, project=args.project, topic=args.topic, title=title,
        access_limitations=[limitations], uncertainty=[uncertainty],
    )
    if initial:
        report.update(initial)
    if args.report_file:
        document = json_file(args.report_file)
        if not isinstance(document, dict) or document.keys() - set(FIELDS):
            raise ValueError("Report file contains invalid fields")
        for field in ("project", "topic"):
            if field in document and document[field] != report[field]:
                raise ValueError("Report file project and topic must match the selected scope")
        report.update(document)
    for field in ("source_id", "title", "coverage_start", "coverage_end"):
        value = getattr(args, field)
        if value is not None:
            report[field] = value
    for field in LISTS:
        values = getattr(args, field)
        if values is not None:
            report[field] = [value.strip() for value in values.split(",") if value.strip()]
    return report


def stable_request(report, prefix, identity=None):
    if report["source_id"] is None:
        binding = json.dumps([identity, report], sort_keys=True, separators=(",", ":"), ensure_ascii=False)
        report["source_id"] = prefix + "-" + hashlib.sha256(binding.encode()).hexdigest()[:32]
    return request(report)


def deliver(args, payload):
    if not args.send:
        print(json.dumps(payload, ensure_ascii=True, indent=2))
        return None
    if not args.client or not args.trust:
        raise ValueError("Supply --client and --trust with --send")
    token = read_secret("Contributor token: ")
    link = BrainLink(args.endpoint, args.client, token, args.trust)
    receipt = json.loads(link.request("contribute", **payload))
    body = payload["body"].encode()
    if (not isinstance(receipt, dict) or not isinstance(receipt.get("id"), str)
            or not re.fullmatch("[0-9a-f]{32}", receipt["id"]) or type(receipt.get("size")) is not int
            or receipt["size"] != len(body) or receipt.get("sha256") != hashlib.sha256(body).hexdigest()
            or type(receipt.get("replayed")) is not bool):
        raise ValueError("Device returned a different contribution receipt")
    print(json.dumps(receipt))
    return receipt
