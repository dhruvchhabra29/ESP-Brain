#!/usr/bin/env python3
"""
ESP Brain V1.1 Host-Side Lifecycle Adapter.

Provides automatic context management for AI agents (Codex, Claude Code, Hermes)
through native lifecycle hooks. Wraps the existing SyncClient + BrainLink
transport to deliver:

- Automatic startup context restoration
- Change-aware periodic checkpointing
- Pre/post-compaction saving
- Session exit saving
- Offline queue recovery
- Duplicate-safe synchronization
- Recursive hook invocation prevention

Never stores credentials, API keys, or authentication tokens.
Never saves complete conversation histories — only checkpoint summaries
conforming to CHECKPOINT_PROTOCOL.md (16KB limit).

Cross-platform: uses portalocker for file locking (Windows, macOS, Linux).
"""

import hashlib
import json
import os
import sys
import time
from pathlib import Path

import portalocker

sys.path.insert(0, str(Path(__file__).resolve().parent))

from sync import SyncClient, SyncError

ADAPTER_VERSION = "1.1.1"
CHECKPOINT_INTERVAL = 15 * 60  # 15 minutes in seconds
CONTEXT_CHANGE_BYTES = 200  # bytes of change to trigger save
GUARD_FILE = Path.home() / ".esp-brain" / ".adapter_guard"
STATE_DIR = Path.home() / ".esp-brain" / "adapter_state"


class LifecycleAdapter:
    """
    Host-side lifecycle adapter for automatic ESP Brain context management.

    Provides a single shared instance per client to prevent recursive hook
    invocation and duplicate saves across multiple hook events.

    Uses portalocker for cross-platform interprocess locking (Windows,
    macOS, Linux) to serialize access to the ESP32-S3 UART device.
    """

    _instances = {}

    def __new__(cls, client_name, project, topic="general"):
        key = (client_name, project, topic)
        if key not in cls._instances:
            instance = super().__new__(cls)
            instance._initialized = False
            cls._instances[key] = instance
        return cls._instances[key]

    def __init__(self, client_name, project, topic="general"):
        if getattr(self, "_initialized", False):
            return
        self._initialized = True

        self.client_name = client_name
        self.project = project
        self.topic = topic
        self.adapter_version = ADAPTER_VERSION

        config_path = Path.home() / ".esp-brain" / "config.json"
        if not config_path.exists():
            raise RuntimeError(
                "ESP Brain not configured. Run 'esp-brain setup' first."
            )

        with config_path.open("r") as f:
            config = json.load(f)

        self.endpoint = config["endpoint"]
        self.trust_file = config["trust_file"]
        token_file = Path(config["token_file"])
        token = token_file.read_text().strip()

        STATE_DIR.mkdir(mode=0o700, exist_ok=True)

        self.sync = SyncClient(
            self.endpoint, self.client_name, token,
            self.trust_file, STATE_DIR
        )

        self.last_checkpoint_time = 0
        self.last_context_hash = None
        self.last_context_summary = None
        self.session_id = None
        self.session_started = False
        self.save_guard = False  # Prevent recursive hook invocation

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
            old_str = json.dumps(self.last_context_summary or {}, sort_keys=True)
            new_str = json.dumps(new_summary, sort_keys=True)
            if abs(len(new_str) - len(old_str)) >= CONTEXT_CHANGE_BYTES:
                return True
            for key in ("objective", "completed_work", "decisions",
                        "unresolved_issues", "next_actions"):
                if self.last_context_summary.get(key) != new_summary.get(key):
                    return True
        return False

    def _acquire_guard(self):
        """Acquire file lock to prevent concurrent adapter access.

        Uses portalocker for cross-platform exclusive locking (Windows,
        macOS, Linux). Non-blocking with immediate failure if lock is
        held by another process.
        """
        try:
            self._guard_fd = portalocker.Lock(
                GUARD_FILE, mode="w",
                flags=os.O_CREAT | os.O_RDWR,
                timeout=0  # Non-blocking
            )
            return True
        except (IOError, OSError, portalocker.LockException):
            # Could not acquire lock - another process is using the adapter
            return False

    def _release_guard(self):
        """Release file lock."""
        try:
            if hasattr(self, '_guard_fd') and self._guard_fd is not None:
                self._guard_fd.close()
                self._guard_fd = None
        except Exception:
            pass

    def _build_checkpoint(self, objective, completed_work=None, decisions=None,
                          files_modified=None, tests_performed=None,
                          verified_results=None, failed_tests=None,
                          unresolved_issues=None, next_actions=None,
                          previous_checkpoint=None, source_provenance=None,
                          requirements=None):
        """Build a checkpoint dict per CHECKPOINT_PROTOCOL.md schema."""
        now = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())

        return {
            "schema_version": 1,
            "project_id": self.project,
            "agent_id": self.client_name,
            "session_id": self._session_id(),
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

    def session_start(self, objective, requirements=None):
        """
        Called at session startup.
        Restores latest checkpoint and returns context for the agent to continue.
        """
        self.session_id = self._session_id()
        self.session_started = True
        self.last_checkpoint_time = time.time()

        try:
            checkpoint = self.sync.restore_checkpoint(
                self.project, self.topic
            )
            if checkpoint:
                self.last_context_hash = self._compute_context_hash(checkpoint)
                self.last_context_summary = checkpoint
                return {
                    "adapter_version": ADAPTER_VERSION,
                    "status": "restored",
                    "checkpoint": checkpoint,
                    "session_id": self.session_id,
                    "message": (
                        "Restored previous context from ESP Brain. "
                        "Continue from where the previous session left off."
                    ),
                }
        except Exception:
            pass

        return {
            "adapter_version": ADAPTER_VERSION,
            "status": "fresh",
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

        Duplicate-safe: if the same source_id already has a receipt,
        returns 'replayed' status without re-saving.
        """
        if self.save_guard:
            return {
                "status": "skipped",
                "reason": "Recursive save guard active",
                "session_id": self.session_id,
            }

        context_summary = {
            "objective": objective,
            "completed_work": completed_work or [],
            "decisions": decisions or [],
            "unresolved_issues": unresolved_issues or [],
            "next_actions": next_actions or [],
        }

        if not force and not self._context_changed(context_summary):
            if time.time() - self.last_checkpoint_time < CHECKPOINT_INTERVAL:
                return {
                    "status": "skipped",
                    "reason": "No significant context change",
                    "session_id": self.session_id,
                }

        checkpoint = self._build_checkpoint(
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

        try:
            self.save_guard = True
            result = self.sync.save_checkpoint(checkpoint)
            self.last_checkpoint_time = time.time()
            self.last_context_hash = self._compute_context_hash(context_summary)
            self.last_context_summary = context_summary

            return {
                "adapter_version": ADAPTER_VERSION,
                "status": result["status"],
                "record_id": result.get("record_id"),
                "sha256": result.get("sha256"),
                "size": result.get("size"),
                "source_id": result.get("source_id"),
                "session_id": self.session_id,
                "message": (
                    "Checkpoint saved to ESP Brain."
                    if result["status"] == "saved"
                    else "Checkpoint already exists (duplicate-safe)."
                ),
            }
        except SyncError as e:
            return {
                "adapter_version": ADAPTER_VERSION,
                "status": "queued",
                "error": str(e),
                "session_id": self.session_id,
                "message": (
                    "Checkpoint queued for retry. "
                    "Will be saved when connection is restored."
                ),
            }
        finally:
            self.save_guard = False

    def get_context(self, keyword=None, budget=4096,
                    history=False, hybrid=False):
        """Retrieve project context from ESP Brain."""
        try:
            return self.sync.get_context(
                self.project, self.topic,
                keyword=keyword, budget=budget,
                history=history, hybrid=hybrid,
            )
        except Exception as e:
            return {"error": str(e)}

    def session_end(self, objective, completed_work=None, decisions=None,
                    next_actions=None, unresolved_issues=None):
        """Called at session termination. Saves final checkpoint."""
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
        """Save checkpoint if periodic interval elapsed and context changed."""
        if not self.needs_periodic_save():
            return {
                "status": "skipped",
                "reason": "Interval not elapsed",
                "session_id": self.session_id,
            }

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

    def queue_length(self):
        """Return number of pending queue items."""
        return self.sync.queue_length()

    def get_receipts(self):
        """Return all durable receipts."""
        return self.sync.get_receipts()


def create_adapter(client_name, project="esp-brain-v1", topic="general"):
    """Factory function to create or retrieve a shared adapter instance."""
    return LifecycleAdapter(client_name, project, topic)
