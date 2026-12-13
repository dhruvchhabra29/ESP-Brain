#!/usr/bin/env python3
"""
ESP Brain automatic context management for Hermes.

Integrates with Hermes's session lifecycle to:
- Restore latest checkpoint at session startup
- Save checkpoint after significant tasks
- Periodic checkpoint saving (~15 min when context changes)
- Save before session termination
- Save before context compaction where supported

Uses the active Hermes assistant to summarize its own work — no additional
LLM or inference API.
"""

import hashlib
import json
import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from sync import SyncClient

HERMES_STATE_DIR = Path.home() / ".hermes" / "esp-brain"
CHECKPOINT_INTERVAL = 15 * 60  # 15 minutes in seconds
CONTEXT_CHANGE_THRESHOLD = 200  # bytes of change to trigger save


class HermesContextManager:
    """Automatic context management for Hermes AI assistant."""

    def __init__(self, client_name="hermes", project="esp-brain-v1",
                 topic="general"):
        config_path = Path.home() / ".esp-brain" / "config.json"
        if not config_path.exists():
            raise RuntimeError(
                "ESP Brain not configured. Run 'esp-brain setup' first."
            )

        with config_path.open("r") as f:
            config = json.load(f)

        self.client_name = client_name
        self.project = project
        self.topic = topic
        self.endpoint = config["endpoint"]
        self.trust_file = config["trust_file"]

        token_file = Path(config["token_file"])
        token = token_file.read_text().strip()

        work_dir = HERMES_STATE_DIR
        work_dir.mkdir(mode=0o700, exist_ok=True)

        self.sync = SyncClient(
            self.endpoint, self.client_name, token,
            self.trust_file, work_dir
        )

        self.last_checkpoint_time = 0
        self.last_context_hash = None
        self.session_id = None
        self.session_started = False

    def _session_id(self):
        """Generate or retrieve session ID."""
        if self.session_id is None:
            ts = time.strftime("%Y%m%d-%H%M%S", time.gmtime())
            h = hashlib.sha256(
                f"{self.client_name}:{ts}".encode()
            ).hexdigest()[:8]
            self.session_id = f"{self.client_name}-{ts}-{h}"
        return self.session_id

    def _compute_context_hash(self, context_summary):
        """Compute hash of context to detect changes."""
        return hashlib.sha256(
            json.dumps(context_summary, sort_keys=True).encode()
        ).hexdigest()

    def _context_changed(self, new_summary):
        """Check if context has meaningfully changed since last save."""
        if self.last_context_hash is None:
            return True
        new_hash = self._compute_context_hash(new_summary)
        if new_hash != self.last_context_hash:
            # Check if change is significant (> threshold bytes)
            old_str = json.dumps(self.last_context_summary or {}, sort_keys=True)
            new_str = json.dumps(new_summary, sort_keys=True)
            if abs(len(new_str) - len(old_str)) >= 50:
                return True
            # Also check if key fields changed
            for key in ("objective", "completed_work", "decisions",
                        "unresolved_issues", "next_actions"):
                if self.last_context_summary.get(key) != new_summary.get(key):
                    return True
        return False

    def session_start(self, objective, requirements=None):
        """
        Called at Hermes session startup.
        Restores latest checkpoint and returns context for Hermes to continue.
        """
        self.session_id = self._session_id()
        self.session_started = True
        self.last_checkpoint_time = time.time()

        # Try to restore latest checkpoint
        try:
            checkpoint = self.sync.restore_checkpoint(
                self.project, self.topic
            )
            if checkpoint:
                self.last_context_hash = self._compute_context_hash(checkpoint)
                self.last_context_summary = checkpoint
                return {
                    "restored": True,
                    "checkpoint": checkpoint,
                    "session_id": self.session_id,
                    "message": (
                        "Restored previous context from ESP Brain. "
                        "Continue from where the previous session left off."
                    ),
                }
        except Exception:
            # No previous checkpoint — start fresh
            pass

        return {
            "restored": False,
            "checkpoint": None,
            "session_id": self.session_id,
            "message": "No previous context found. Starting fresh session.",
        }

    def save_checkpoint(self, objective, completed_work=None, decisions=None,
                        files_modified=None, tests_performed=None,
                        verified_results=None, failed_tests=None,
                        unresolved_issues=None, next_actions=None,
                        previous_checkpoint=None, source_provenance=None,
                        requirements=None, force=False):
        """
        Save a context checkpoint to ESP Brain.

        Called after significant tasks, periodically (~15 min),
        before context compaction, or before session termination.

        Returns dict with save status.
        """
        now = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())

        # Build context summary for change detection
        context_summary = {
            "objective": objective,
            "completed_work": completed_work or [],
            "decisions": decisions or [],
            "unresolved_issues": unresolved_issues or [],
            "next_actions": next_actions or [],
        }

        # Skip if nothing changed and not forced
        if not force and not self._context_changed(context_summary):
            if time.time() - self.last_checkpoint_time < CHECKPOINT_INTERVAL:
                return {
                    "status": "skipped",
                    "reason": "No significant context change",
                    "session_id": self.session_id,
                }

        # Build checkpoint per CHECKPOINT_PROTOCOL.md
        checkpoint = {
            "schema_version": 1,
            "project_id": self.project,
            "agent_id": self.client_name,
            "session_id": self.session_id,
            "timestamp": now,
            "objective": objective,
            "requirements": requirements or [],
            "completed_work": completed_work or [],
            "decisions": decisions or [],
            "files_modified": files_modified or [],
            "tests_performed": tests_performed or [],
            "verified_results": verified_results or [],
            "failed_tests": failed_tests or [],
            "unresolved_issues": unresolved_issues or [],
            "next_actions": next_actions or [],
            "previous_checkpoint": previous_checkpoint or None,
            "source_provenance": source_provenance or [],
        }

        try:
            result = self.sync.save_checkpoint(checkpoint)
            self.last_checkpoint_time = time.time()
            self.last_context_hash = self._compute_context_hash(context_summary)
            self.last_context_summary = context_summary

            return {
                "status": result["status"],
                "record_id": result["record_id"],
                "sha256": result["sha256"],
                "session_id": self.session_id,
                "message": (
                    "Checkpoint saved to ESP Brain."
                    if result["status"] == "saved"
                    else "Checkpoint already exists (duplicate-safe)."
                ),
            }
        except Exception as e:
            return {
                "status": "failed",
                "error": str(e),
                "session_id": self.session_id,
                "message": (
                    "Checkpoint queued for retry. "
                    "Will be saved when connection is restored."
                ),
            }

    def get_context(self, keyword=None, budget=4096):
        """Retrieve project context from ESP Brain."""
        try:
            return self.sync.get_context(
                self.project, self.topic,
                keyword=keyword, budget=budget
            )
        except Exception as e:
            return {"error": str(e)}

    def session_end(self, objective, completed_work=None, decisions=None,
                    next_actions=None, unresolved_issues=None):
        """
        Called at Hermes session termination.
        Saves final checkpoint before ending session.
        """
        return self.save_checkpoint(
            objective=objective,
            completed_work=completed_work or [],
            decisions=decisions or [],
            unresolved_issues=unresolved_issues or [],
            next_actions=next_actions or [],
            force=True,
        )

    def needs_periodic_save(self):
        """Check if periodic checkpoint interval has elapsed."""
        return (
            self.session_started
            and (time.time() - self.last_checkpoint_time) >= CHECKPOINT_INTERVAL
        )

    def periodic_save(self, objective, completed_work=None, decisions=None,
                      next_actions=None, unresolved_issues=None):
        """Save checkpoint if periodic interval has elapsed and context changed."""
        if not self.needs_periodic_save():
            return {"status": "skipped", "reason": "Interval not elapsed"}

        return self.save_checkpoint(
            objective=objective,
            completed_work=completed_work or [],
            decisions=decisions or [],
            unresolved_issues=unresolved_issues or [],
            next_actions=next_actions or [],
            force=True,
        )

    def flush_pending(self):
        """Flush any pending checkpoints (retry queued items)."""
        saved, failed = self.sync.flush_queue()
        return {"saved": saved, "failed": failed}

    def device_health(self):
        """Check ESP Brain device health."""
        try:
            return self.sync.device_health()
        except Exception as e:
            return {"error": str(e)}


def hermes_session_start(objective, requirements=None, client_name="hermes",
                         project="esp-brain-v1", topic="general"):
    """Entry point for Hermes session startup.
    Called automatically at the start of each Hermes session.
    """
    mgr = HermesContextManager(client_name, project, topic)
    return mgr.session_start(objective, requirements)


def hermes_save_checkpoint(objective, completed_work=None, decisions=None,
                           files_modified=None, tests_performed=None,
                           verified_results=None, failed_tests=None,
                           unresolved_issues=None, next_actions=None,
                           previous_checkpoint=None, source_provenance=None,
                           requirements=None, client_name="hermes",
                           project="esp-brain-v1", topic="general"):
    """Entry point for saving a Hermes session checkpoint."""
    mgr = HermesContextManager(client_name, project, topic)
    return mgr.save_checkpoint(
        objective=objective,
        completed_work=completed_work,
        decisions=decisions,
        files_modified=files_modified,
        tests_performed=tests_performed,
        verified_results=verified_results,
        failed_tests=failed_tests,
        unresolved_issues=unresolved_issues,
        next_actions=next_actions,
        previous_checkpoint=previous_checkpoint,
        source_provenance=source_provenance,
        requirements=requirements,
    )


def hermes_session_end(objective, completed_work=None, decisions=None,
                       next_actions=None, unresolved_issues=None,
                       client_name="hermes", project="esp-brain-v1",
                       topic="general"):
    """Entry point for Hermes session termination."""
    mgr = HermesContextManager(client_name, project, topic)
    return mgr.session_end(
        objective=objective,
        completed_work=completed_work,
        decisions=decisions,
        next_actions=next_actions,
        unresolved_issues=unresolved_issues,
    )


def hermes_periodic_save(objective, completed_work=None, decisions=None,
                         next_actions=None, unresolved_issues=None,
                         client_name="hermes", project="esp-brain-v1",
                         topic="general"):
    """Entry point for periodic checkpoint saving (~15 min)."""
    mgr = HermesContextManager(client_name, project, topic)
    return mgr.periodic_save(
        objective=objective,
        completed_work=completed_work,
        decisions=decisions,
        next_actions=next_actions,
        unresolved_issues=unresolved_issues,
    )


def hermes_flush_pending(client_name="hermes", project="esp-brain-v1",
                         topic="general"):
    """Flush pending checkpoint queue."""
    mgr = HermesContextManager(client_name, project, topic)
    return mgr.flush_pending()
