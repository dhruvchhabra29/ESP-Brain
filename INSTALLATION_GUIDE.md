# ESP Brain — User Installation Guide

**Version:** v1.0.0  
**Date:** 2026-12-12

---

## Prerequisites

- **Hardware:** ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM) with USB OTG support
- **USB Drive:** FAT32 formatted (for device storage)
- **Host:** macOS or Linux with Python 3.9+
- **ESP-IDF:** v5.5.6 installed

---

## 1. First-Time Installation

### 1.1 Clone and Build Firmware

```bash
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
git checkout v1-completion

# Activate ESP-IDF environment
source esp-env.sh

# Build firmware
idf.py -C firmware build

# Flash to ESP32-S3 (replace PORT with your device)
idf.py -C firmware -p /dev/cu.usbmodem5AB90796581 flash
```

### 1.2 Provision Device Clients

After flashing, connect via serial (115200 baud):

```bash
# Using idf.py monitor
idf.py -C firmware -p /dev/cu.usbmodem5AB90796581 monitor
```

On the device console, provision clients for each AI assistant:

```bash
# Provision Hermes client (admin access)
client-grant hermes esp-brain-v1 admin aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa

# Provision Codex client (read + contribute)
client-grant codex esp-brain-v1 read-contribute bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb

# Provision Claude Code client (read + contribute)
client-grant claude esp-brain-v1 read-contribute cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc
```

**Note:** Each client gets a unique 64-character hex token. Save these securely.

### 1.3 Start Hotspot (for HTTPS API access)

```bash
# On device console - start saved hotspot profile or create new one
link-resume
# OR for first time:
link-start <size>
# ... paste WiFi configuration frame ...
```

The hotspot will be available at `https://192.168.4.1` with the device certificate.

---

## 2. Adding an AI Assistant

### 2.1 Install Client Tools

```bash
cd ESP-Brain
source esp-env.sh
pip3 install -r clients/requirements.txt
```

### 2.2 Configure Assistant (using `esp-brain setup`)

```bash
# For Hermes
python3 -m clients.setup --agent hermes

# For Codex
python3 -m clients.setup --agent codex

# For Claude Code
python3 -m clients.setup --agent claude
```

The setup wizard will:
1. Ask for device endpoint (default: `https://192.168.4.1`)
2. Ask for device certificate path (e.g., `cert.pem`)
3. Test device connectivity
4. Detect installed AI agents
5. Configure MCP server for each agent
6. Save configuration to `~/.esp-brain/config.json` (owner-only permissions)

### 2.3 Manual Configuration (Alternative)

Create `~/.esp-brain/config.json`:

```json
{
  "endpoint": "https://192.168.4.1",
  "trust_file": "/path/to/cert.pem",
  "client": "hermes",
  "project": "esp-brain-v1",
  "token_file": "/home/user/.esp-brain/token.txt",
  "auto_save": true,
  "checkpoint_interval": 15
}
```

Save token to `~/.esp-brain/token.txt` (64 hex chars, owner-only: `chmod 600`).

---

## 3. Adding a Project

Projects provide isolated namespaces. Each client is granted access to specific projects.

```bash
# On device console - grant client access to new project
client-grant hermes my-project admin aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
client-grant codex my-project read-contribute bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
```

Update `~/.esp-brain/config.json`:
```json
{
  "project": "my-project",
  "topic": "general"
}
```

---

## 4. Enabling Automatic Context Saving

### 4.1 Hermes Integration

The `hermes_integration.py` module provides automatic context management:

```python
from clients.hermes_integration import (
    hermes_session_start,
    hermes_save_checkpoint,
    hermes_session_end,
    hermes_periodic_save,
    hermes_flush_pending
)

# At session startup
result = hermes_session_start(
    objective="Implement feature X",
    requirements=["Req 1", "Req 2"]
)
if result["restored"]:
    print(f"Restored context: {result['message']}")

# After significant task completion
hermes_save_checkpoint(
    objective="Implement feature X",
    completed_work=["Implemented core logic", "Added tests"],
    decisions=["Used pattern Y"],
    next_actions=["Integrate with API"],
    files_modified=["src/feature.py", "tests/test_feature.py"]
)

# Periodic save (call every ~15 min during active work)
hermes_periodic_save(
    objective="Implement feature X",
    completed_work=["Implemented core logic", "Added tests"],
    decisions=["Used pattern Y"],
    next_actions=["Integrate with API"]
)

# At session end
hermes_session_end(
    objective="Implement feature X",
    completed_work=["Implemented core logic", "Added tests", "Integrated with API"],
    decisions=["Used pattern Y"],
    next_actions=["Deploy to staging"]
)

# Flush any pending checkpoints (e.g., after network restore)
hermes_flush_pending()
```

### 4.2 Codex Integration

**MCP Server (Recommended for Codex v0.175.0+):**
```bash
# Start MCP server (stdio)
python3 -m clients.mcp_server \
  --client codex \
  --project esp-brain-v1 \
  --trust cert.pem \
  --token-file ~/.esp-brain/token.txt
```

Register in Codex MCP configuration (`~/.codex/mcp.json`):
```json
{
  "mcpServers": {
    "esp-brain": {
      "command": "python3",
      "args": [
        "/path/to/ESP-Brain/clients/mcp_server.py",
        "--client", "codex",
        "--project", "esp-brain-v1",
        "--trust", "/path/to/cert.pem",
        "--token-file", "~/.esp-brain/token.txt"
      ]
    }
  }
}
```

**Available MCP Tools for Codex:**
- `brain_context` — Compile project context (keyword/hybrid search)
- `brain_search` — Find authorized inbox/wiki records
- `brain_restore` — Restore saved checkpoint
- `brain_save` — Save checkpoint to durable storage
- `brain_contribute` — Submit source report with receipt

**⚠️ Known Limitation:** HTTPS/TLS device API currently fails with `ConnectionResetError` during handshake (ESP32 `esp_https_server` + mbedTLS). MCP tools discover correctly but cannot execute remote calls via hotspot. Workaround: Use UART for direct device access, or wait for firmware fix.

**CLI Alternative (Instruction-Assisted):**
```bash
# Preview report locally
python3 -m clients.codex_integration --project esp-brain-v1 --topic storage \
  --report-file codex_report.json --dry-run

# Submit to ESP Brain (via UART)
python3 -m clients.codex_integration --project esp-brain-v1 --topic storage \
  --report-file codex_report.json --send --client codex --trust cert.pem
```

### 4.3 MCP Server (for Hermes, Claude Code, Generic)

```bash
# Start MCP server (stdio)
python3 -m clients.mcp_server \
  --client hermes-reader \
  --project esp-brain-v1 \
  --trust cert.pem \
  --token-file ~/.esp-brain/token.txt
```

Register in your AI assistant's MCP configuration:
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
- `brain_context` - Compile project context
- `brain_search` - Search records
- `brain_restore` - Restore checkpoint
- `brain_save` - Save checkpoint
- `brain_contribute` - Submit source report

**⚠️ Known Limitation:** HTTPS/TLS hotspot API fails during handshake — all MCP tools will fail with "The scoped device request failed" when attempting remote calls. UART-based operations work correctly.

---

## 5. Checking Synchronization Status

### 5.1 Device Status

```bash
# On device console
status

# Output example:
# SEARCH_INDEX status=rebuilt scanned=1413 indexed=1412 rejected=0 error=0
# STATE READY
```

### 5.2 Client Health Check

```python
from clients.sync import SyncClient
from clients.brainlink import BrainLink

link = BrainLink(
    "https://192.168.4.1",
    "hermes",
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    "cert.pem"
)
client = SyncClient(link, "hermes", "token", "cert.pem", Path("~/.hermes/esp-brain"))
health = client.device_health()
print(f"Storage: {health}")
```

### 5.3 Check Pending Queue

```python
pending = client.queue_length()
print(f"Pending checkpoints: {pending}")
```

---

## 6. Switching Between Assistants

Each assistant uses its own client credential. No shared context files.

```bash
# Assistant A (Hermes) - saves checkpoint
# ... work happens ...
hermes_session_end(...)

# Assistant B (Codex) - restores and continues
# Uses its own credential (codex / bbbb...)
# Restores latest checkpoint via MCP or REST API
result = client.restore_checkpoint("esp-brain-v1", "general")
# Continues work...
```

**Key Points:**
- Each assistant has unique client credential
- Project isolation enforced (ERR 403 if wrong project)
- Revoked clients denied (ERR 401)
- No shared local files - all context via ESP Brain

---

## 7. Recovering Unsynchronized Checkpoints

If the device is unreachable during a save, checkpoints are queued locally:

```python
# Check pending queue
pending = client.queue_length()

# Flush when connectivity restored
saved, failed = client.flush_queue()
print(f"Synced: {saved}, Failed: {failed}")

# View receipts (durable proof of storage)
receipts = client.get_receipts()
for source_id, receipt in receipts.items():
    print(f"  {source_id}: {receipt['receipt']['status']} at {receipt['timestamp']}")
```

**Receipt Verification:**
- Each save returns `record_id`, `sha256`, `size`
- Re-submitting same `source_id` returns `replayed` status
- Device-side deduplication prevents duplicates

---

## 8. Revoking Agent Access

```bash
# On device console
client-revoke codex

# Verify revoked
client-grant codex esp-brain-v1 read-contribute bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb
# Returns: ERR 401 invalid client credential (if re-provisioning with same name)
```

---

## 9. Troubleshooting

| Issue | Solution |
|-------|----------|
| `Connection refused` | Hotspot not running. Run `link-resume` or `link-start` on device. |
| `ERR 401 invalid client credential` | Token mismatch. Re-provision with `client-grant`. |
| `ERR 403 project scope denied` | Client not granted access to project. Run `client-grant <client> <project> <role> <token>`. |
|| `ERR 429` | Rate limited. Wait and retry (auto-handled by client). |
|| `ENFILE errors` | Too many open files. Restart device. |
|| Checkpoint save fails | Check device connectivity. Pending queue auto-retries on reconnect. |
|| No records found | Verify correct project/topic. Check `inbox-find` on device. |
|| `ConnectionResetError` on HTTPS | TLS handshake fails on ESP32 hotspot. Use UART for direct access; fix in next firmware. |

---

## 10. Verified Capabilities & Limitations

### ✅ Verified (Physical Testing)
- Ingestion with durable receipts (`INBOX_SAVED`/`INBOX_REPLAY`)
- Replay returns `INBOX_REPLAY` with same record ID
- Reboot persistence (records survive power cycle)
- Project isolation (ERR 403 cross-project)
- Client revocation (ERR 401 after revoke)
- Checkpoint save/restore via UART and REST
- Client-find, client-context with keyword search
- Keeper maintenance bounded to ~1s slices
- 1400+ indexed entries on device
- **MCP tool discovery and protocol** — 5 tools discovered (brain_context, brain_search, brain_restore, brain_save, brain_contribute)
- **Hermes automatic hooks** — Session startup, post-task, periodic, pre-compaction, session exit, offline queue

### ⚠️ Known Limitations
- Hybrid retrieval ~8s worst case (2s margin vs 10s deadline)
- Host serial latency ~15s overhead (device meets 10s internally)
- UART throughput limits physical full-vault test (~8s/record)
- **HTTPS/TLS hotspot API fails during handshake** — MCP tools discover but cannot execute remote calls via hotspot; blocks Codex/Claude Code from automatic remote checkpoint operations

### ❌ Explicitly Unverified
- **Physical encrypted restoration** — No second USB drive available
- **Off-network VPN access** — No gateway; WireGuard stub only
- **Power consumption measurements** — No measurement equipment
- **Full 24-hour stability** — Bounded runs pass; 24h not yet completed

---

## 11. Commands Quick Reference

### Device Console (UART, 115200 baud)
```bash
# Storage
inbox-add <project> <topic> <contributor> <source_id> <created> <evidence> <size> <title>
inbox-read <record_id>
inbox-find <offset> <keyword>
status
metrics

# Clients
client-grant <name> <project> <role> <token>
client-revoke <name>

# Checkpoints
client-checkpoint <client> <token> <project> <topic> * json 4096 current - -
client-restore <client> <token> <project> <topic> latest

# Hotspot
link-resume
link-start <size>  # + frame
link-status

# Keeper
keeper-status
keeper-prepare <record_id>
keeper-review <record_id>
keeper-apply <record_id>
```

### Host Commands
```bash
# Setup
python3 -m clients.setup [--check|--uninstall|--agent <hermes|codex|claude>]

# Direct REST (via brainlink)
python3 -m clients.brainlink --endpoint https://192.168.4.1 \
  --client hermes --trust cert.pem <action> <request.json>

# MCP Server
python3 -m clients.mcp_server --client <name> --project <project> \
  --trust cert.pem --token-file ~/.esp-brain/token.txt

# Sync utilities
python3 -c "from clients.sync import SyncClient; c=SyncClient(...); print(c.device_health())"
```

---

## License

Apache-2.0. See LICENSE and NOTICE.