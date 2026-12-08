#!/usr/bin/env python3
"""Local model client tooling for ESP Brain.

This module provides integration with local LLM inference servers
(Ollama, llama.cpp, vLLM) to generate reviewed reports for ESP Brain.
"""

import argparse
import json
import sys
from datetime import datetime, timezone
from pathlib import Path
from urllib.parse import urljoin

try:
    from .report import request, MAX_REPORT, FIELDS, LISTS
    from .brainlink import BrainLink, BrainLinkError, arguments
    from .private_input import read_secret
except ImportError:
    from report import request, MAX_REPORT, FIELDS, LISTS
    from brainlink import BrainLink, BrainLinkError, arguments
    from private_input import read_secret

import urllib.request
import urllib.error


LOCAL_MODEL_TEMPLATE = {
    "contributor": "local-model",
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
        "Local model output only. No external conversation history.",
        "Model capabilities and knowledge cutoff apply."
    ],
    "uncertainty": [
        "Local model may hallucinate or omit details.",
        "Output quality depends on model size and quantization."
    ],
}


def call_ollama(base_url, model, prompt, system_prompt=None, options=None):
    """Call Ollama API."""
    url = urljoin(base_url, "/api/generate")
    payload = {
        "model": model,
        "prompt": prompt,
        "stream": False,
        "options": options or {"temperature": 0.3, "top_p": 0.9},
    }
    if system_prompt:
        payload["system"] = system_prompt

    req = urllib.request.Request(
        url,
        data=json.dumps(payload).encode(),
        headers={"Content-Type": "application/json"},
    )
    with urllib.request.urlopen(req, timeout=120) as response:
        return json.loads(response.read())["response"]


def call_llamacpp(base_url, model, prompt, system_prompt=None, options=None):
    """Call llama.cpp server API (OpenAI-compatible)."""
    url = urljoin(base_url, "/v1/chat/completions")
    messages = []
    if system_prompt:
        messages.append({"role": "system", "content": system_prompt})
    messages.append({"role": "user", "content": prompt})

    payload = {
        "model": model,
        "messages": messages,
        "temperature": options.get("temperature", 0.3) if options else 0.3,
        "max_tokens": options.get("max_tokens", 2048) if options else 2048,
        "stream": False,
    }

    req = urllib.request.Request(
        url,
        data=json.dumps(payload).encode(),
        headers={"Content-Type": "application/json"},
    )
    with urllib.request.urlopen(req, timeout=120) as response:
        data = json.loads(response.read())
        return data["choices"][0]["message"]["content"]


def call_vllm(base_url, model, prompt, system_prompt=None, options=None):
    """Call vLLM API (OpenAI-compatible)."""
    return call_llamacpp(base_url, model, prompt, system_prompt, options)


PROVIDERS = {
    "ollama": (call_ollama, "http://localhost:11434"),
    "llamacpp": (call_llamacpp, "http://localhost:8080"),
    "vllm": (call_vllm, "http://localhost:8000"),
}


SYSTEM_PROMPT = """You are a technical assistant creating a structured report for the ESP Brain knowledge system.
Extract key facts, decisions, progress, next steps, and questions from the provided context.
Output ONLY valid JSON matching this exact schema:

{
  "facts": ["string"],
  "decisions": ["string"],
  "progress": ["string"],
  "next_steps": ["string"],
  "questions": ["string"],
  "evidence": ["string"]
}

Each array contains up to 24 strings. Strings must be non-empty and <= 768 bytes.
Keep entries concise and factual. Evidence items should be references (commit hashes, file paths, URLs)."""


def generate_report_content(provider_func, base_url, model, context, system_prompt):
    """Generate report content using a local model."""
    prompt = f"""Context to analyze:
{context}

Extract structured information as JSON. Focus on technical facts, decisions made, progress completed, next steps needed, open questions, and evidence references."""
    return provider_func(base_url, model, prompt, system_prompt, {"temperature": 0.3})


def create_local_model_report(args, model_output):
    """Create a report from local model output."""
    report = LOCAL_MODEL_TEMPLATE.copy()

    report["project"] = args.project
    report["topic"] = args.topic
    report["title"] = args.title or f"Local model ({args.provider}) report"
    report["source_id"] = args.source_id or f"local-{args.provider}-{datetime.now(timezone.utc).strftime('%Y%m%d-%H%M%S')}"
    report["created_at"] = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    report["contributor"] = f"local-{args.provider}"

    if args.coverage_start:
        report["coverage_start"] = args.coverage_start
    if args.coverage_end:
        report["coverage_end"] = args.coverage_end

    # Parse model output
    try:
        parsed = json.loads(model_output)
        for field in LISTS:
            if field in parsed and isinstance(parsed[field], list):
                report[field] = [str(v)[:768] for v in parsed[field] if v][:24]
    except json.JSONDecodeError:
        # Fallback: put raw output in facts
        report["facts"] = [model_output[:768]]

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


def submit_report(endpoint, client, trust_file, report_data):
    """Submit the report to ESP Brain."""
    token = read_secret("Local model contributor token: ")
    link = BrainLink(endpoint, client, token, trust_file)
    response = link.request("contribute", **report_data)
    return json.loads(response)


def main():
    parser = argparse.ArgumentParser(
        description="Local model client tooling for ESP Brain",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""
Examples:
  # Use Ollama to generate a report from context file
  python -m clients.local_model --project my-project --topic research \
    --provider ollama --model llama3.1 --context-file context.txt

  # Use llama.cpp server
  python -m clients.local_model --project my-project --topic auth \
    --provider llamacpp --model my-model --base-url http://localhost:8080 \
    --context-file session_notes.txt

  # Preview without submitting
  python -m clients.local_model --project my-project --topic research \
    --provider ollama --model llama3.1 --context-file context.txt --dry-run
        """
    )

    arguments(parser)
    parser.add_argument("--project", required=True, help="Project identifier")
    parser.add_argument("--topic", required=True, help="Topic identifier")
    parser.add_argument("--provider", required=True, choices=list(PROVIDERS.keys()), help="Local model provider")
    parser.add_argument("--model", required=True, help="Model name")
    parser.add_argument("--base-url", help="Provider base URL (default: provider standard)")
    parser.add_argument("--source-id", help="Explicit source ID")
    parser.add_argument("--title", help="Report title")
    parser.add_argument("--coverage-start", help="Coverage start date (YYYY-MM-DD)")
    parser.add_argument("--coverage-end", help="Coverage end date (YYYY-MM-DD)")
    parser.add_argument("--context-file", type=Path, required=True, help="Context file to analyze")
    parser.add_argument("--system-prompt", help="Custom system prompt (default: built-in)")
    parser.add_argument("--report-file", type=Path, help="Base JSON report file to merge with")
    parser.add_argument("--dry-run", action="store_true", help="Print request without submitting")

    for field in LISTS:
        parser.add_argument(f"--{field.replace('_', '-')}", help=f"Comma-separated {field}")

    args = parser.parse_args()

    try:
        # Read context
        with open(args.context_file, "r") as f:
            context = f.read()

        if len(context) > 16000:
            parser.exit(1, "Context file too large (max ~16KB)\n")

        # Get provider function and default URL
        provider_func, default_url = PROVIDERS[args.provider]
        base_url = args.base_url or default_url

        # Generate report content (skip for dry-run)
        system_prompt = args.system_prompt or SYSTEM_PROMPT
        if args.dry_run:
            model_output = '{"facts":["Dry run - no model called"],"decisions":[],"progress":[],"next_steps":[],"questions":[],"evidence":[]}'
        else:
            print(f"Calling {args.provider} at {base_url} with model {args.model}...", file=sys.stderr)
            model_output = generate_report_content(provider_func, base_url, args.model, context, system_prompt)
            print(model_output, file=sys.stderr)

        report_data = create_local_model_report(args, model_output)

        if args.dry_run:
            print(json.dumps(report_data, ensure_ascii=False, indent=2))
            return

        receipt = submit_report(args.endpoint, args.client, args.trust, report_data)
        print(json.dumps(receipt, ensure_ascii=False))

    except (ValueError, BrainLinkError, OSError, urllib.error.URLError, json.JSONDecodeError) as error:
        parser.exit(1, f"Local model contribution failed: {error}\n")


if __name__ == "__main__":
    main()