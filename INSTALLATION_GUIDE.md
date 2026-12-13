# ESP Brain — User Installation Guide

**Version:** v1.1.3 — Universal Auto Memory & Cross-Platform Compatibility  
**Date:** 2026-12-13

---

## Prerequisites

| Component | Requirement |
|-----------|-------------|
| Hardware | ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM) with USB OTG support |
| USB Drive | FAT32 formatted (for device storage) |
| Host OS | Windows 10 22H2+, Windows 11, macOS (Apple Silicon or Intel), Linux x64/ARM64 |
| Python | 3.11+ (3.12 recommended). Python 3.14 has a known cryptography dependency issue |
| ESP-IDF | v5.5.6 (only needed for firmware development, not installation) |

---

## 1. First-Time Installation

### 1.1 Clone the Repository

```bash
# macOS / Linux
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain

# Windows (Command Prompt or PowerShell)
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
```

### 1.2 Build and Flash Firmware (Optional)

If your ESP32-S3 already has V1.0/V1.1 firmware, skip this step. The V1.1 firmware binaries are reused from V1.0.0 and verified.

```bash
# Activate ESP-IDF environment
source esp-env.sh          # macOS/Linux
# or: esp-env.bat          # Windows

# Build firmware
idf.py -C firmware build

# Flash to ESP32-S3
# macOS:
idf.py -C firmware -p /dev/cu.usbmodemXXXX flash
# Linux:
idf.py -C firmware -p /dev/ttyUSB0 flash
# Windows:
idf.py -C firmware -p COM3 flash
```

### 1.3 Provision Device Clients

After flashing, connect via serial (115200 baud, 8N1, DTR=0, RTS=0):

```bash
# macOS:
idf.py -C firmware -p /dev/cu.usbmodemXXXX monitor
# Linux:
idf.py -C firmware -p /dev/ttyUSB0 monitor
# Windows:
idf.py -C firmware -p COM3 monitor
```

On the device console, provision clients for each AI assistant:

```bash
# Provision Hermes client (read-contribute access)
client-grant hermes esp-brain-v1 read-contribute <sha256_digest>

# Provision Codex client (read-contribute access)
client-grant codex esp-brain-v1 read-contribute <sha256_digest>

# Provision Claude Code client (read-contribute access)
client-grant claude esp-brain-v1 read-contribute <sha256_digest>
```

**Note:** Each client gets a unique 64-character hex token. The SHA-256 digest is computed locally by the installer — raw tokens are never sent to the device.

---

## 2. Adding an AI Assistant

### 2.1 Install Client Tools

```bash
# macOS / Linux
cd ESP-Brain
pip3 install -r clients/requirements.txt

# Windows
cd ESP-Brain
pip install -r clients/requirements.txt
```

### 2.2 Run the Setup Wizard

The setup wizard automatically detects your OS, Python version, serial devices,
installed AI agents, and existing configuration.

**macOS / Linux:**
```bash
python3 setup.py
```

**Windows:**
```cmd
python setup.py
```

Or for a specific agent:

```bash
# macOS / Linux
python3 setup.py --agent hermes
python3 setup.py --agent codex
python3 setup.py --agent claude

# Windows
python setup.py --agent hermes
python setup.py --agent codex
python setup.py --agent claude
```

The setup wizard will:

1. Detect operating system and architecture
2. Check Python version and dependencies
3. Scan for connected ESP32-S3 serial devices (cross-platform)
4. Test device connectivity
5. Detect installed AI agents (Codex, Claude Code, Hermes)
6. Provision credentials via `client-grant` (UART only)
7. Configure MCP server for each agent
8. Install lifecycle hooks for automatic context management
9. Save configuration to `~/.esp-brain/config.json` (owner-only permissions)

### 2.3 Non-Interactive / Agent-Driven Setup

When invoked by an AI agent, the installer reads the hook event from stdin and
configures automatically. The agent should:

1. Read [AGENTS.md](AGENTS.md)
2. Run `python3 setup.py --doctor` to check prerequisites
3. Run `python3 setup.py` to start installation
4. Approve credential provisioning and hook installation when prompted
5. Run `python3 setup.py --doctor` again to verify

---

## 3. Cross-Platform Serial Detection

ESP Brain uses `serial.tools.list_ports` for cross-platform device detection:

| Platform | Device Pattern | Example |
|----------|---------------|---------|
| Windows | COM1–COM256 | `COM3`, `COM10`, `COM256` |
| macOS | /dev/cu.usbmodem* | `/dev/cu.usbmodem5AB90796581` |
| Linux | /dev/ttyUSB*, /dev/ttyACM* | `/dev/ttyUSB0`, `/dev/ttyACM0` |

The correct ESP32-S3 device is detected using hardware identifiers (VID/PID)
and name matching. An arbitrary serial device is never selected.

When opening or closing serial connections, RTS/DTR are left disabled to
prevent unintended ESP32-S3 hardware resets.

---

## 4. Cross-Platform Project Memory Portability

The same physical ESP Brain device works when moved between Windows and macOS.
Project identity is repository-based (not path-dependent):

| macOS Path | Windows Path | Same Memory Scope? |
|------------|--------------|-------------------|
| `/Users/user/Documents/project` | `C:\Users\User\Documents\project` | Yes (same repo) |

To enroll a project explicitly, run setup in that project directory with a
unique project ID. Memory is not automatically captured for unrelated projects.

---

## 5. Management Commands

| Command | Description |
|---------|-------------|
| `python3 setup.py` / `python setup.py` | Interactive setup wizard |
| `python3 setup.py --doctor` / `python setup.py --doctor` | Full diagnostics (PASS/FAIL/BLOCKED/NOT APPLICABLE) |
| `python3 setup.py --status` / `python setup.py --status` | Agent integration status |
| `python3 setup.py --repair` / `python setup.py --repair` | Repair configuration problems |
| `python3 setup.py --check` / `python setup.py --check` | Verify configuration |
| `python3 setup.py --uninstall` / `python setup.py --uninstall` | Safe removal (preserves device memory) |
| `python3 setup.py --json` / `python setup.py --json` | Structured JSON output |

---

## 6. Enabling Automatic Context Saving

Once hooks are installed, each agent automatically:

1. **Restores context** on session start (reads latest checkpoint)
2. **Saves checkpoints** after meaningful work (Write, Edit, apply_patch)
3. **Saves periodically** (every 15 minutes when context changes)
4. **Saves before compaction** (prevents context loss)
5. **Saves on session exit** (final checkpoint)
6. **Retries offline** (queues checkpoints when device is disconnected)

---

## 7. Checking Synchronization Status

```bash
# macOS / Linux
python3 setup.py --doctor
python3 setup.py --status

# Windows
python setup.py --doctor
python setup.py --status
```

Device health can also be checked via the MCP `brain_context` tool or directly
on the device console with the `status` command.

---

## 8. Switching Between Assistants

Each assistant uses its own client credential. Project isolation is enforced
(ERR 403 for cross-project access). No shared local files — all context flows
through ESP Brain.

```bash
# Assistant A (Codex) saves checkpoint
# ... work happens ...
# Automatic save via native hook

# Assistant B (Claude Code) restores and continues
# Uses its own credential (claude / different digest)
# Automatic restore on session start
```

---

## 9. Recovering Unsynchronized Checkpoints

If the device is unreachable during a save, checkpoints are queued locally:

```python
from clients.sync import SyncClient

pending = client.queue_length()  # Count pending items
saved, failed = client.flush_queue()  # Retry on reconnection
receipts = client.get_receipts()  # Durable proof of storage
```

Each save returns `record_id`, `sha256`, `size`. Re-submitting the same
`source_id` returns `replayed` status (duplicate-safe).

---

## 10. Revoking Agent Access

```bash
# On device console (UART, 115200 baud)
client-revoke codex
```

After revocation, the client receives ERR 401 for all subsequent operations.

---

## 11. Troubleshooting

| Problem | Likely Cause | Solution |
|---------|--------------|----------|
| Device not found | USB not connected | Connect ESP32-S3 via USB OTG |
| No COM ports detected | Driver not installed | Install ESP32-S3 USB-to-UART driver |
| COM port above COM9 | Windows COM port enumeration | Supported — COM1-COM256 |
| ERR 401 | Invalid credential | Re-provision via `client-grant` |
| ERR 403 | Wrong project scope | Use correct project ID |
| ERR 503 | Storage unavailable | Connect USB drive to ESP32-S3 |
| Hooks not firing | Not trusted | Approve hooks in agent settings |
| Offline queue full | Device disconnected | Reconnect and run `--repair` |
| Python 3.14 import error | cryptography incompatibility | Use Python 3.11 or 3.12 |
| `chmod 600` not effective | Windows ACLs differ | File is user-scoped on Windows |

---

## 12. Commands Quick Reference

### Device Console (UART, 115200 baud)

| Command | Purpose |
|---------|---------|
| `client-grant <name> <project> <role> <digest>` | Provision client credentials |
| `client-revoke <name>` | Revoke client access |
| `client-checkpoint <name> <token> <project> <topic> * json 4096 current` | Save checkpoint |
| `client-restore <name> <token> <project> <topic> latest` | Restore checkpoint |
| `status` | Device status |
| `health` | Device health |

### Host Commands

| Command | Purpose |
|---------|---------|
| `python3 setup.py --doctor` | Full diagnostics |
| `python3 setup.py --status` | Integration status |
| `python3 setup.py --repair` | Repair configuration |
| `python3 setup.py --uninstall` | Safe removal |
| `python3 -m unittest discover -s tests/host` | Run Python tests |

---

## License

Apache-2.0. See LICENSE and NOTICE.
