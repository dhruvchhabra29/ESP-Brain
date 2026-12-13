# ESP Brain — Multi-Agent Integration Guide

**Version:** v1.0.0-rc.1  
**Date:** 2026-12-12

---

## Overview

ESP Brain supports multiple AI assistants connecting simultaneously with independent, scoped credentials. Each assistant accesses the device through its own client identity, enabling project isolation and revocation.

---

## Supported Integration Types

### ✅ Automatic (Code-Implemented Hooks)

| Agent | Startup Restore | Post-Task Save | Periodic Save | Pre-Compaction | Session Exit | Offline Queue |
|-------|----------------|----------------|---------------|----------------|--------------|---------------|
| **Hermes** | ✅ | ✅ | ✅ | ✅ | ✅ | ✅ |

**Hermes Integration** (`clients/hermes_integration.py`):
- `hermes_session_start(objective, requirements)` — restores latest checkpoint
- `hermes_save_checkpoint(objective, completed_work, decisions, next_actions, files_modified)` — saves checkpoint
- `hermes_periodic_save(objective, completed_work, decisions, next_actions)` — saves if context changed
- `hermes_session_end(objective, completed_work, decisions, next_actions)` — final checkpoint
- `hermes_flush_pending()` — retries queued checkpoints after network restore

### ⚠️ Instruction-Assisted (Assistant Must Be Told to Call)

| Agent | Startup Restore | Post-Task Save | Periodic Save | Pre-Compaction | Session Exit | Offline Queue |
|-------|----------------|----------------|---------------|----------------|--------------|---------------|
| **Codex** | ❌ | ⚠️ CLI | ❌ | ❌ | ⚠️ CLI | ❌ |
| **Claude Code** | ❌ | ⚠️ CLI | ❌ | ❌ | ⚠️ CLI | ❌ |

**Codex Integration** (`clients/codex_integration.py`):
```bash
# Preview report locally
python3 -m clients.codex_integration --project esp-brain-v1 --topic storage \
  --report-file codex_report.json --dry-run

# Submit to ESP Brain
python3 -m clients.codex_integration --project esp-brain-v1 --topic storage \
  --report-file codex_report.json --send --client codex --trust cert.pem
```

**Claude Code Integration** (`clients/claude_integration.py`):
```bash
# With Git evidence
python3 -m clients.claude_integration --project esp-brain-v1 --topic auth \
  --repository . --cursor-file cursor.json --send --client claude --trust cert.pem
```

### 🔌 Generic MCP Clients (Any MCP-Compatible Agent)

```bash
# Start MCP server (stdio)
python3 -m clients.mcp_server \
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
      "command": "python3",
      "args": [
        "/path/to/ESP-Brain/clients/mcp_server.py",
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

## Physical Verification Results (2026-12-12)

### ✅ Verified Working

| Test | Result | Evidence |
|------|--------|----------|
| Hermes → ESP Brain checkpoint save | ✅ PASS | `CHECKPOINT_REPLAY a2e05aff38bdbe57ac4d48f6abbacd04` |
| Hermes → ESP Brain checkpoint restore | ✅ PASS | `CHECKPOINT_READ a2e05aff38bdbe57ac4d48f6abbacd04` |
| MCP server initialization | ✅ PASS | Protocol v2025-11-25, 5 tools discovered |
| MCP tool discovery | ✅ PASS | brain_context, brain_search, brain_restore, brain_save, brain_contribute |
| Client credential provisioning | ✅ PASS | `client-grant codex esp-brain-v1 contribute <token>` |
| Project isolation | ✅ PASS | ERR 403 on cross-project access |
| Client revocation | ✅ PASS | ERR 401 after `client-revoke codex` |
| Reboot persistence | ✅ PASS | Checkpoint survives power cycle |

### ❌ Known Limitations

| Limitation | Status | Impact |
|------------|--------|--------|
| **HTTPS/TLS device API** | Connection reset during handshake | MCP tools cannot reach device via hotspot; use UART for direct device access |
| **Codex automatic hooks** | Not implemented in Codex | Requires instruction-assisted saving via CLI |
| **Claude Code automatic hooks** | Not implemented in Claude Code | Requires instruction-assisted saving via CLI |
| **Hotspot config frame format** | Undocumented | `link-start` requires specific frame format |

---

## Cross-Provider Continuity Test

### Test Setup
- **Project:** `esp-brain-v1`
- **Topic:** `multi-agent-isolation`
- **Hermes Client:** `testclient` (token: `dddd...`, role: read-contribute)
- **Codex Client:** `codex` (token: `1f0db161e24a54adbd747e821195547778e5b95093f875ec5ffa27dc51373f58`, role: contribute)

### Hermes → ESP Brain → Codex

1. **Hermes saves checkpoint** via UART:
   ```
   client-checkpoint testclient <token> esp-brain-v1 storage * json <size> current - -
   ```
   Result: `CHECKPOINT_REPLAY a2e05aff38bdbe57ac4d48f6abbacd04`

2. **Checkpoint content** (verified on device):
   - Objective: "Implement project isolation for multi-agent memory access"
   - 5 requirements, 3 decisions, 3 unfinished tasks
   - 4 completed work items, 4 next actions

3. **Codex MCP server** discovers 5 tools ✅

4. **Codex retrieves checkpoint** via MCP:
   - `brain_restore` tool invoked
   - **FAILS**: "The scoped device request failed" (TLS connection reset)

### Codex → ESP Brain → Hermes

1. **Codex attempts save** via MCP `brain_save`:
   - Checkpoint validation rejects "token" word in content ✅
   - With clean checkpoint: **FAILS** (TLS connection reset)

2. **Hermes retrieves** via UART:
   - `client-restore testclient <token> esp-brain-v1 storage latest`
   - Result: `CHECKPOINT_READ a2e05aff38bdbe57ac4d48f6abbacd04` (original Hermes checkpoint)

---

## Installation Commands (Exact)

### One-Time Setup
```bash
# Build and flash firmware
cd ~/Documents/ESP-Brain
source esp-env.sh
idf.py -C firmware build
idf.py -C firmware -p /dev/cu.usbmodem5AB90796581 flash

# Provision clients (on device UART)
client-grant hermes esp-brain-v1 admin aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
client-grant codex esp-brain-v1 read-contribute bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
client-grant claude esp-brain-v1 read-contribute cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc

# Start hotspot (on device UART)
link-start <config_size>
# ... paste WiFi config frame ...
```

### Hermes Integration
```bash
# Install
pip3 install -r clients/requirements.txt

# Configure MCP
python3 -m clients.mcp_server \
  --client hermes-reader \
  --project esp-brain-v1 \
  --trust cert.pem \
  --token-file ~/.esp-brain/token.txt
```

### Codex Integration
```bash
# Install
pip3 install -r clients/requirements.txt

# Configure (manual - no setup wizard for Codex yet)
# Create ~/.codex/mcp.json with esp-brain server config

# Submit reports
python3 -m clients.codex_integration --project esp-brain-v1 --topic storage \
  --report-file codex_report.json --send --client codex --trust cert.pem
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
| Codex automatic hooks | ❌ Not supported by Codex |
| Cross-provider continuity | ⚠️ Partial (UART only) |

**Final Recommendation:** v1.0.0-rc.1 with documented HTTPS/TLS limitation. Full cross-provider continuity requires HTTPS fix in future firmware.