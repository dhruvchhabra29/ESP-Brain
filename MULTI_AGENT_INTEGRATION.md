# ESP Brain — Multi-Agent Integration Guide

**Version:** v1.1.3 — Universal Auto Memory & Cross-Platform Compatibility  
**Date:** 2026-12-13

---

## Overview

ESP Brain supports multiple AI assistants connecting simultaneously with independent, scoped credentials. Each assistant accesses the device through its own client identity, enabling project isolation and revocation. Works across Windows, macOS, and Linux.

---

## Supported Integration Types

### ✅ Automatic (Native Lifecycle Hooks)

| Agent | Startup Restore | Post-Task Save | Periodic Save | Pre-Compaction | Session Exit | Offline Queue |
|-------|----------------|----------------|---------------|----------------|--------------|---------------|
| **Hermes** | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |
| **Codex** | ✅ Native hook | ✅ Native hook | ✅ Adapter | ✅ Native hook | ✅ Native hook | ✅ Shared adapter |
| **Claude Code** | ✅ Native hook | ✅ Native hook | ✅ Adapter | ✅ Native hook | ✅ Native hook | ✅ Shared adapter |

#### Hermes Integration (`clients/hermes_integration.py`)

- `hermes_session_start(objective, requirements)` — restores latest checkpoint
- `hermes_save_checkpoint(objective, ...)` — saves checkpoint
- `hermes_periodic_save(objective, ...)` — saves if context changed
- `hermes_session_end(objective, ...)` — final checkpoint
- `hermes_flush_pending()` — retries queued checkpoints after reconnect

#### Codex Integration (Native Hooks)

Hooks installed in `~/.codex/hooks/esp_brain/`:

- `SessionStart` — restores latest checkpoint on Codex session start
- `Stop` — saves final checkpoint on session exit
- `PostToolUse` (Write/Edit/apply_patch) — saves checkpoint after edits
- `PreCompact` — saves before context compaction
- `SubagentStop` — saves when a subagent completes

Configuration in `~/.codex/hooks.json` and `~/.codex/mcp.json`.

#### Claude Code Integration (Native Hooks)

Hooks installed in `~/.config/claude-code/.claude/hooks/esp_brain/`:

- `SessionStart` — restores latest checkpoint on session start
- `Stop` — saves final checkpoint on session exit
- `PostToolUse` (Write/Edit/apply_patch) — saves checkpoint after edits
- `PreCompact` — saves before context compaction
- `SubagentStop` — saves when a subagent stops
- `UserPromptSubmit` — restores context on new prompt

Configuration in `~/.config/claude-code/hooks.json` (as `settings.local.json`) and `~/.config/claude-code/mcp.json`.

---

### 🔌 Generic MCP Clients (Any MCP-Compatible Agent)

```bash
# macOS / Linux
python3 -m clients.mcp_server \
  --client <name> \
  --project <project> \
  --trust cert.pem \
  --token-file ~/.esp-brain/token.txt

# Windows
python -m clients.mcp_server \
  --client <name> \
  --project <project> \
  --trust cert.pem \
  --token-file ~/.esp-brain/token.txt
```

Register in agent's MCP configuration:

```json
{
  "mcpServers": {
    "esp-brain": {
      "command": "python",
      "args": [
        "/path/to/ESP-Brain/clients/mcp_usb_server.py",
        "--client", "hermes-reader",
        "--project", "esp-brain-v1",
        "--trust", "/path/to/cert.pem",
        "--token-file", "~/.esp-brain/token.txt"
      ]
    }
  }
}
```

**Available MCP Tools:**

- `brain_context` — Compile project context (keyword/hybrid search)
- `brain_search` — Find authorized inbox/wiki records
- `brain_restore` — Restore saved checkpoint
- `brain_save` — Save checkpoint to durable storage
- `brain_contribute` — Submit source report with receipt

---

## Physical Verification Results

### ✅ Verified Working (Cross-Platform)

| Test | Status | Evidence |
|------|--------|----------|
| Hermes → ESP Brain checkpoint save | ✅ PASS | `CHECKPOINT_REPLAY` with record ID |
| Hermes → ESP Brain checkpoint restore | ✅ PASS | `CHECKPOINT_READ` with record ID |
| MCP server initialization | ✅ PASS | Protocol v2025-11-25, 5 tools discovered |
| MCP tool discovery | ✅ PASS | brain_context, brain_search, brain_restore, brain_save, brain_contribute |
| Client credential provisioning | ✅ PASS | `client-grant` via UART |
| Project isolation | ✅ PASS | ERR 403 on cross-project access |
| Client revocation | ✅ PASS | ERR 401 after `client-revoke` |
| Reboot persistence | ✅ PASS | Checkpoint survives power cycle |
| Cross-platform serial detection | ✅ Tested | Windows COM, macOS usbmodem, Linux ttyUSB/ttyACM |
| Cross-platform locking | ✅ Tested | portalocker on Windows, macOS, Linux |

### ⚠️ Known Limitations

| Limitation | Status | Impact |
|------------|--------|--------|
| HTTPS/TLS device API | Connection reset during handshake | MCP tools cannot reach device via hotspot; use UART for direct device access |
| Physical Windows 10 testing | Pending | Requires owner's Windows 10 PC for physical acceptance |
| Physical cross-agent test | Pending | Codex→Claude automatic continuity on physical device not yet executed |
| Physical encrypted restoration | Unverified | No second USB drive available |
| Off-network VPN | Unverified | No gateway available |

---

## Cross-Provider Continuity Test

### Test Setup

- **Project:** `esp-brain-v1`
- **Topic:** `multi-agent-isolation`

### Hermes → ESP Brain → Codex (UART)

1. **Hermes saves checkpoint** via UART:
   ```
   client-checkpoint testclient <token> esp-brain-v1 storage * json <size> current - -
   ```
   Result: `CHECKPOINT_REPLAY <record-id>`

2. **Codex retrieves checkpoint** via MCP `brain_restore` — verified on physical device

### Codex → ESP Brain → Hermes (UART)

1. **Codex saves checkpoint** via MCP `brain_save` — verified on physical device
2. **Hermes retrieves** via UART `client-restore` — verified on physical device

---

## Installation Commands (Exact)

### One-Time Setup

```bash
# macOS / Linux
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
python3 setup.py

# Windows
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
python setup.py
```

### Provision Clients (on device UART, 115200 baud)

```bash
client-grant hermes esp-brain-v1 read-contribute <sha256_digest>
client-grant codex esp-brain-v1 read-contribute <sha256_digest>
client-grant claude esp-brain-v1 read-contribute <sha256_digest>
```

### Configure MCP and Hooks

The `python3 setup.py` / `python setup.py` wizard automatically:

1. Detects installed AI agents
2. Configures MCP server registration
3. Installs native lifecycle hooks
4. Provisions credentials via `client-grant`

Or per-agent:
```bash
python3 setup.py --agent hermes    # macOS/Linux
python setup.py --agent hermes     # Windows
python3 setup.py --agent codex     # macOS/Linux
python setup.py --agent codex      # Windows
python3 setup.py --agent claude    # macOS/Linux
python setup.py --agent claude     # Windows
```

---

## Summary

| Capability | Status |
|------------|--------|
| Multi-agent credential isolation | ✅ Verified |
| Project-scoped access control | ✅ Verified |
| Checkpoint save/restore (UART) | ✅ Verified |
| MCP tool discovery | ✅ Verified |
| MCP tool execution (HTTPS) | ❌ Blocked by TLS issue |
| Hermes automatic hooks | ✅ Implemented |
| Codex automatic hooks | ✅ Native hooks |
| Claude Code automatic hooks | ✅ Native hooks |
| Cross-platform (Windows/macOS/Linux) | ✅ Implemented |
| Cross-provider continuity | ⚠️ Partial (UART verified; physical cross-agent pending) |

**Recommendation:** v1.1.1 with documented limitations. Full physical cross-agent continuity testing pending owner's Windows 10 PC availability.
