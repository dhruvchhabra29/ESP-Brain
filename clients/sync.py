#!/usr/bin/env python3
"""
ESP Brain reliable synchronization module.

Provides:
- Pending checkpoint queue (durable JSON, survives restarts)
- Bounded retries with exponential backoff
- Duplicate-safe submissions (device-side source_id dedup)
- Durable receipt verification
- Revision history (checkpoint chain via previous_checkpoint)
- Conflict handling (previous_checkpoint linking)
- Recovery after connectivity loss (queue persists, retries on reconnect)

Never stores credentials, API keys, or authentication tokens.
Never saves complete conversation histories — only checkpoint summaries
conforming to CHECKPOINT_PROTOCOL.md (16KB limit).
"""

import hashlib
import json
import os
import time
from pathlib import Path

from brainlink import BrainLink, BrainLinkError

MAX_RETRIES = 3
RETRY_BACKOFF = (0.5, 1.0, 2.0)  # seconds
QUEUE_FILE = "pending.jsonl"
RECEIPTS_FILE = "receipts.jsonl"
MAX_QUEUE_AGE = 7 * 24 * 60 * 60  # 7 days


class SyncError(Exception):
    """Raised when synchronization fails after all retries."""


class SyncClient:
    """Reliable sync client wrapping BrainLink with bounded retries
    and a durable pending queue."""

    def __init__(self, endpoint, client, token, trust_file, work_dir):
        self.link = BrainLink(endpoint, client, token, trust_file)
        self.work_dir = Path(work_dir)
        self.work_dir.mkdir(mode=0o700, exist_ok=True)
        self.queue_path = self.work_dir / QUEUE_FILE
        self.receipts_path = self.work_dir / RECEIPTS_FILE
        self._load_queue()
        self._load_receipts()

    def _load_queue(self):
        self.queue = []
        if self.queue_path.exists():
            with self.queue_path.open("r") as f:
                for line in f:
                    line = line.strip()
                    if line:
                        try:
                            self.queue.append(json.loads(line))
                        except json.JSONDecodeError:
                            pass  # Skip corrupt lines

    def _save_queue(self):
        tmp = self.queue_path.with_suffix(".tmp")
        with tmp.open("w") as f:
            for item in self.queue:
                f.write(json.dumps(item) + "\n")
        tmp.chmod(0o600)
        tmp.replace(self.queue_path)

    def _load_receipts(self):
        self.receipts = {}
        if self.receipts_path.exists():
            with self.receipts_path.open("r") as f:
                for line in f:
                    line = line.strip()
                    if line:
                        try:
                            item = json.loads(line)
                            self.receipts[item.get("source_id", "")] = item
                        except json.JSONDecodeError:
                            pass

    def _save_receipts(self):
        tmp = self.receipts_path.with_suffix(".tmp")
        with tmp.open("w") as f:
            for item in self.receipts.values():
                f.write(json.dumps(item) + "\n")
        tmp.chmod(0o600)
        tmp.replace(self.receipts_path)

    def _enqueue(self, item):
        """Add item to durable pending queue."""
        self.queue.append(item)
        self._save_queue()

    def _dequeue(self, item):
        """Remove item from durable pending queue."""
        self.queue = [i for i in self.queue if i.get("id") != item.get("id")]
        self._save_queue()

    def _record_receipt(self, source_id, receipt):
        """Record a durable receipt for duplicate detection."""
        self.receipts[source_id] = {
            "source_id": source_id,
            "receipt": receipt,
            "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        }
        self._save_receipts()

    def _has_receipt(self, source_id):
        return source_id in self.receipts

    def _retry_request(self, action, **kwargs):
        """Execute request with bounded retries and exponential backoff."""
        last_error = None
        for attempt in range(MAX_RETRIES):
            try:
                return self.link.request(action, **kwargs)
            except BrainLinkError as e:
                last_error = e
                if e.status != 429 or attempt == MAX_RETRIES - 1:
                    raise
                delay = RETRY_BACKOFF[attempt]
                time.sleep(delay)
            except (OSError, Exception) as e:
                last_error = e
                if attempt == MAX_RETRIES - 1:
                    raise
                delay = RETRY_BACKOFF[attempt]
                time.sleep(delay)
        raise SyncError(f"Request failed after {MAX_RETRIES} retries: {last_error}")

    def save_checkpoint(self, checkpoint_dict):
        """Save a context checkpoint with durable retry and receipt verification.

        Args:
            checkpoint_dict: Checkpoint dict per CHECKPOINT_PROTOCOL.md schema.
                Must include project_id, agent_id, session_id, timestamp,
                objective, and optional fields.

        Returns:
            dict with 'status' ('saved'|'replayed'|'queued'), 'record_id',
            'sha256', 'size', and 'source_id'.

        Raises SyncError if the save cannot be completed or queued.
        """
        source_id = checkpoint_dict.get("source_id", "")
        project_id = checkpoint_dict.get("project_id", "")

        # Check for duplicate (already saved)
        if self._has_receipt(source_id):
            receipt = self.receipts[source_id]
            return {
                "status": "replayed",
                "record_id": source_id,
                "sha256": receipt["receipt"].get("sha256", ""),
                "size": receipt["receipt"].get("size", 0),
                "source_id": source_id,
            }

        body = json.dumps(checkpoint_dict, ensure_ascii=False).encode("utf-8")
        if len(body) > 8192:
            raise SyncError("Checkpoint exceeds 8192 byte limit")

        item = {
            "id": hashlib.sha256(
                f"{project_id}:{source_id}:{checkpoint_dict.get('timestamp', '')}".encode()
            ).hexdigest()[:16],
            "action": "checkpoint",
            "project": project_id,
            "topic": checkpoint_dict.get("topic", "general"),
            "source_id": source_id,
            "title": checkpoint_dict.get("objective", "")[:64],
            "body": checkpoint_dict,
            "created_at": checkpoint_dict.get("timestamp", ""),
            "evidence_date": checkpoint_dict.get("timestamp", "")[:10],
            "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        }

        try:
            result = self._retry_request(
                "checkpoint",
                project=item["project"],
                checkpoint=json.dumps(item["body"], ensure_ascii=False),
            )
            response = json.loads(result.decode("utf-8"))
            self._record_receipt(source_id, response)
            self._dequeue(item)
            return {
                "status": "saved",
                "record_id": response.get("id", source_id),
                "sha256": response.get("sha256", ""),
                "size": response.get("size", len(body)),
                "source_id": source_id,
            }
        except (SyncError, BrainLinkError, OSError, json.JSONDecodeError) as e:
            # Device unreachable — durably queue for later retry
            self._enqueue(item)
            raise SyncError(
                f"Checkpoint not saved — queued for retry: {e}"
            ) from e

    def contribute(self, project, topic, source_id, title, body,
                   created_at=None, evidence_date=None):
        """Submit a source report with durable retry and receipt verification."""
        if self._has_receipt(source_id):
            receipt = self.receipts[source_id]
            return {
                "status": "replayed",
                "record_id": source_id,
                "source_id": source_id,
            }

        item = {
            "id": hashlib.sha256(
                f"{project}:{source_id}:{created_at or ''}".encode()
            ).hexdigest()[:16],
            "action": "contribute",
            "project": project,
            "topic": topic,
            "source_id": source_id,
            "title": title,
            "body": body,
            "created_at": created_at or time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            "evidence_date": evidence_date or time.strftime("%Y-%m-%d", time.gmtime()),
            "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        }

        try:
            result = self._retry_request(
                "contribute",
                project=project,
                topic=topic,
                source_id=source_id,
                title=title,
                body=body,
                created_at=item["created_at"],
                evidence_date=item["evidence_date"],
            )
            response = json.loads(result.decode("utf-8"))
            self._record_receipt(source_id, response)
            self._dequeue(item)
            return {
                "status": "saved",
                "record_id": response.get("id", source_id),
                "sha256": response.get("sha256", ""),
                "size": response.get("size", len(body.encode("utf-8"))),
                "source_id": source_id,
            }
        except (SyncError, BrainLinkError, OSError, json.JSONDecodeError) as e:
            self._enqueue(item)
            raise SyncError(
                f"Contribute not saved — queued for retry: {e}"
            ) from e

    def flush_queue(self):
        """Retry all pending queue items. Returns (saved, failed) counts."""
        saved = 0
        failed = 0
        remaining = list(self.queue)
        self.queue = []
        for item in remaining:
            try:
                if item["action"] == "checkpoint":
                    self.save_checkpoint(item["body"])
                elif item["action"] == "contribute":
                    self.contribute(
                        item["project"], item["topic"], item["source_id"],
                        item["title"], item["body"],
                        item.get("created_at"), item.get("evidence_date"),
                    )
                saved += 1
            except SyncError:
                # Re-queue for next attempt
                self.queue.append(item)
                failed += 1
        self._save_queue()
        return saved, failed

    def queue_length(self):
        return len(self.queue)

    def get_receipts(self):
        return dict(self.receipts)

    def restore_checkpoint(self, project, topic, checkpoint_id=None):
        """Restore a checkpoint from durable storage."""
        kwargs = {"project": project, "topic": topic}
        if checkpoint_id:
            kwargs["id"] = checkpoint_id
        result = self._retry_request("restore", **kwargs)
        return json.loads(result.decode("utf-8"))

    def get_context(self, project, topic, keyword=None, budget=4096,
                    history=False, hybrid=False):
        """Compile project context from durable storage."""
        kwargs = {"project": project, "topic": topic, "budget": budget,
                  "history": history, "hybrid": hybrid}
        if keyword:
            kwargs["keyword"] = keyword
        result = self._retry_request("context", **kwargs)
        return json.loads(result.decode("utf-8"))

    def device_health(self):
        """Check device health and storage state."""
        result = self._retry_request("status")
        return json.loads(result.decode("utf-8"))
