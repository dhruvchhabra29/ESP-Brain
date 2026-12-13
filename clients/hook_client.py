#!/usr/bin/env python3
"""
ESP Brain V1.1 Hook CLI Wrapper.

Called by Codex and Claude Code native lifecycle hooks.
Reads hook event JSON from stdin, invokes the lifecycle adapter,
and returns JSON on stdout for the agent to consume.

Usage (command hook):
    python3 -m clients.hook_client

The hook configuration passes the hook event JSON on stdin.
The CLI determines which adapter method to invoke based on
hook_event_name and extracts relevant fields from the event.

Exit codes:
    0 - Success (hook executed)
    1 - Error (hook failed)
    2 - Configuration error (ESP Brain not set up)
"""

import json
import sys
import traceback
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from lifecycle_adapter import create_adapter, ADAPTER_VERSION


def read_event():
    """Read hook event JSON from stdin."""
    raw = sys.stdin.read()
    if not raw.strip():
        return None
    try:
        return json.loads(raw)
    except json.JSONDecodeError:
        return None


def write_result(result):
    """Write result JSON to stdout."""
    sys.stdout.write(json.dumps(result, ensure_ascii=False))
    sys.stdout.flush()


def write_error(message, code=1):
    """Write error to stderr and exit."""
    sys.stderr.write(message + "\n")
    sys.exit(code)


def extract_fields(event, field_names):
    """Extract named fields from hook event, returning defaults for missing."""
    result = {}
    for field in field_names:
        result[field] = event.get(field, "")
    return result


def handle_session_start(event, client_name, project, topic):
    """Handle SessionStart hook event."""
    adapter = create_adapter(client_name, project, topic)
    objective = event.get("prompt", "") or event.get("message", "")
    requirements = event.get("additional_context", [])
    if isinstance(requirements, str):
        requirements = [requirements]
    elif not isinstance(requirements, list):
        requirements = []

    return adapter.session_start(objective=objective, requirements=requirements)


def handle_save_checkpoint(event, client_name, project, topic):
    """Handle checkpoint save hook event (PostToolUse, Stop, etc.)."""
    adapter = create_adapter(client_name, project, topic)
    fields = extract_fields(event, [
        "objective", "completed_work", "decisions", "files_modified",
        "tests_performed", "verified_results", "failed_tests",
        "unresolved_issues", "next_actions", "previous_checkpoint",
        "source_provenance", "requirements",
    ])

    # Parse JSON fields that may arrive as strings
    for field in ("completed_work", "decisions", "files_modified",
                  "tests_performed", "verified_results", "failed_tests",
                  "unresolved_issues", "next_actions",
                  "previous_checkpoint", "source_provenance",
                  "requirements"):
        val = fields.get(field)
        if isinstance(val, str):
            try:
                fields[field] = json.loads(val)
            except (json.JSONDecodeError, TypeError):
                fields[field] = [val] if val else []

    return adapter.save_checkpoint(**fields)


def handle_pre_compact(event, client_name, project, topic):
    """Handle PreCompact hook event - save before compaction."""
    adapter = create_adapter(client_name, project, topic)
    objective = event.get("prompt", "") or event.get("message", "Context compaction")
    return adapter.session_end(
        objective=objective,
        completed_work=event.get("completed_work", []),
        decisions=event.get("decisions", []),
        next_actions=event.get("next_actions", []),
        unresolved_issues=event.get("unresolved_issues", []),
    )


def handle_periodic_save(event, client_name, project, topic):
    """Handle periodic checkpoint save."""
    adapter = create_adapter(client_name, project, topic)
    objective = event.get("prompt", "") or event.get("message", "Periodic checkpoint")
    return adapter.periodic_save(
        objective=objective,
        completed_work=event.get("completed_work", []),
        decisions=event.get("decisions", []),
        next_actions=event.get("next_actions", []),
        unresolved_issues=event.get("unresolved_issues", []),
    )


def handle_flush_pending(event, client_name, project, topic):
    """Handle offline queue flush."""
    adapter = create_adapter(client_name, project, topic)
    return adapter.flush_pending()


def handle_device_health(event, client_name, project, topic):
    """Handle device health check."""
    adapter = create_adapter(client_name, project, topic)
    return adapter.device_health()


def handle_get_context(event, client_name, project, topic):
    """Handle context retrieval."""
    adapter = create_adapter(client_name, project, topic)
    return adapter.get_context(
        keyword=event.get("keyword"),
        budget=event.get("budget", 4096),
        history=event.get("history", False),
        hybrid=event.get("hybrid", False),
    )


# Map hook event names to handlers
HANDLERS = {
    "SessionStart": handle_session_start,
    "SessionEnd": lambda e, c, p, t: handle_save_checkpoint(e, c, p, t),
    "Stop": lambda e, c, p, t: handle_save_checkpoint(e, c, p, t),
    "PreCompact": handle_pre_compact,
    "PostCompact": lambda e, c, p, t: handle_save_checkpoint(e, c, p, t),
    "UserPromptSubmit": lambda e, c, p, t: handle_save_checkpoint(e, c, p, t),
    "SubagentStop": lambda e, c, p, t: handle_save_checkpoint(e, c, p, t),
    "Interrupt": lambda e, c, p, t: handle_save_checkpoint(e, c, p, t),
    "flush_pending": handle_flush_pending,
    "device_health": handle_device_health,
    "get_context": handle_get_context,
}


def main():
    """Main entry point for hook CLI."""
    try:
        event = read_event()
    except Exception:
        write_error("Failed to read hook event from stdin", 2)
        return 1

    if event is None:
        write_error("No hook event received on stdin", 2)
        return 1

    hook_event_name = event.get("hook_event_name", "")

    # Special synthetic events (not native hook events)
    if hook_event_name in ("flush_pending", "device_health", "get_context",
                           "periodic_save"):
        client_name = event.get("client_name", "hermes")
        project = event.get("project", "esp-brain-v1")
        topic = event.get("topic", "general")
        handler = HANDLERS.get(hook_event_name)
        if not handler:
            write_error(f"Unknown synthetic event: {hook_event_name}", 2)
            return 1
        try:
            result = handler(event, client_name, project, topic)
        except Exception as e:
            write_error(f"Hook execution failed: {e}", 1)
            return 1
        write_result(result)
        return 0

    # Native hook events
    if hook_event_name not in HANDLERS:
        # Unknown event - not an error, just no-op
        write_result({
            "adapter_version": ADAPTER_VERSION,
            "status": "ignored",
            "event": hook_event_name,
            "message": "No handler for this hook event",
        })
        return 0

    # Extract agent configuration from event or environment
    client_name = event.get("client_name") or os.environ.get(
        "ESPBRAIN_CLIENT", "hermes"
    )
    project = event.get("project") or os.environ.get(
        "ESPBRAIN_PROJECT", "esp-brain-v1"
    )
    topic = event.get("topic") or os.environ.get(
        "ESPBRAIN_TOPIC", "general"
    )

    handler = HANDLERS[hook_event_name]
    try:
        result = handler(event, client_name, project, topic)
    except Exception as e:
        tb = traceback.format_exc()
        sys.stderr.write(tb + "\n")
        write_error(f"Hook execution failed: {e}", 1)
        return 1

    write_result(result)
    return 0


if __name__ == "__main__":
    import os
    sys.exit(main())
