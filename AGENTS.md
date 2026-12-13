# ESP Brain — Agent Installation and Development Guide

ESP Brain is a provider-independent personal AI memory and knowledge appliance
built around the ESP32-S3 N16R8 with removable USB storage. It provides
persistent context checkpoints, scoped authorization, and cross-agent memory
without requiring any external inference provider.

This document is the canonical machine-readable installation and development
guide. AI assistants should read it in full before installing, configuring, or
modifying ESP Brain.

## Installation Mode vs Development Mode

ESP Brain has two distinct modes. Choose the one that matches your task:

### Installation Mode (for users and AI assistants setting up ESP Brain)

Use this mode when a user wants to install and use ESP Brain with their AI
agent. The agent should follow this workflow:

1. Clone the repository: `git clone https://github.com/dhruvchhabra29/ESP-Brain`
2. Enter the directory: `cd ESP-Brain`
3. Run the installer:
   - **macOS / Linux:** `python3 setup.py`
   - **Windows:** `python setup.py`
4. Follow the interactive prompts to provision credentials, configure MCP,
   and install lifecycle hooks
5. Run `python3 setup.py --doctor` (macOS/Linux) or `python setup.py --doctor` (Windows)
   to verify everything works
6. Ask the agent to use automatic memory (save/restore checkpoints)

The agent should NOT modify firmware, rebuild the ESP-IDF project, or make
architectural changes in installation mode.

### Development Mode (for firmware and host code changes)

Use this mode when modifying ESP Brain source code:

1. Install ESP-IDF v5.5.6 for `esp32s3`
2. Build: `idf.py -C firmware set-target esp32s3 && idf.py -C firmware build`
3. Flash: `idf.py -C firmware -p <serial-port> flash`
   - macOS: `idf.py -C firmware -p /dev/cu.usbmodemXXXX flash`
   - Linux: `idf.py -C firmware -p /dev/ttyUSB0 flash`
   - Windows: `idf.py -C firmware -p COM3 flash`
4. Run host tests: `sh tests/host/run.sh && sh tests/host/run_inference.sh "$IDF_PATH"`
5. Run Python tests: `python3 -m pip install -r clients/requirements.txt && python3 -m unittest discover -s tests/host -p 'test_*.py'`

## What ESP Brain Is

ESP Brain is a hardware memory appliance for AI assistants. It provides:

- **Persistent memory**: Context checkpoints stored on removable USB storage
  connected to an ESP32-S3
- **Scoped authorization**: Per-agent credentials with project isolation
  (READ / CONTRIBUTE / MAINTAIN / ADMIN roles)
- **Cross-session continuity**: Session A saves a checkpoint; Session B
  (possibly a different agent) retrieves and continues the task
- **Five MCP tools**: brain_context, brain_search, brain_restore, brain_save,
  brain_contribute
- **Automatic lifecycle integration**: Native hooks for Codex, Claude Code,
  and Hermes that save and restore context without manual prompts
- **Offline-first**: Checkpoints are queued locally when the device is
  disconnected and retried on reconnection
- **No mandatory inference provider**: All storage, retrieval, and recovery
  work without any AI provider or cloud service
- **Cross-platform**: Works on Windows 10, Windows 11, macOS (Apple Silicon
  and Intel), and Linux x64 / ARM64 without WSL, Docker or virtual machines

## Supported Hardware

| Component | Requirement |
|-----------|-------------|
| Microcontroller | ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM) |
| Storage | FAT32-formatted USB drive connected to ESP32-S3 USB OTG |
| Host | Windows 10 22H2+, Windows 11, macOS, Linux (Python 3.11+, 3.12 recommended) |
| Connection | USB serial: COM ports (Windows), /dev/cu.usbmodem* (macOS), /dev/ttyUSB* / /dev/ttyACM* (Linux) |

## Supported Platforms

| Platform | Status | Notes |
|----------|--------|-------|
| Windows 10 22H2 x64 | Supported | Native Python, no WSL/Docker required |
| Windows 11 x64 | Supported | Native Python, no WSL/Docker required |
| macOS Apple Silicon | Supported | Tested on M4 Pro |
| macOS Intel | Supported | |
| Linux x64 | Supported | Tested on Debian |
| Linux ARM64 | Supported | Includes Raspberry Pi |
| Windows ARM64 | Untested | |
| WSL2 | Untested | Not required for native Windows support |

## Environment Detection

The installer automatically detects:

- Operating system (Windows, macOS, Linux) and architecture
- Python version (3.11+, 3.12 recommended; Python 3.14 has a known cryptography dependency issue)
- Installed AI agents (Codex, Claude Code, Hermes)
- Connected ESP32-S3 hardware via serial port (cross-platform detection)
- Existing ESP Brain configurations
- MCP server registrations
- Native lifecycle hooks

Run `python3 setup.py --doctor` (macOS/Linux) or `python setup.py --doctor` (Windows)
for a complete diagnostic report.

## Installation Commands

### Interactive setup (recommended)

**macOS and Linux:**
```bash
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
python3 setup.py
```

**Windows (Command Prompt or PowerShell):**
```cmd
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
python setup.py
```

Then follow the prompts:
1. Enter the device endpoint (default: https://192.168.4.1)
2. Provide the device CA certificate (PEM)
3. Provision credentials via UART: `client-grant <name> <project> <role> <digest>`
4. Configure MCP and hooks for detected agents (Codex, Claude Code, Hermes)
5. Enable automatic checkpoint saving

### Non-interactive / agent-driven setup

When invoked by an AI agent, the installer reads the hook event from stdin and
configures automatically. The agent should:

1. Read this AGENTS.md
2. Run `python3 setup.py --doctor` to check prerequisites
3. Run `python3 setup.py` to start installation
4. Approve credential provisioning and hook installation when prompted
5. Run `python3 setup.py --doctor` again to verify

## Supported AI Agents

| Agent | Hook Type | Automatic Save | Automatic Restore | Status |
|-------|-----------|----------------|-------------------|--------|
| Codex | Native lifecycle hooks | ✅ | ✅ | Supported |
| Claude Code | Native lifecycle hooks | ✅ | ✅ | Supported |
| Hermes | Python integration module | ✅ | ✅ | Supported |

### Agent Capabilities

- **Session start restore**: Automatically loads the latest checkpoint when a session begins
- **Post-tool save**: Automatically saves after Write/Edit/apply_patch
- **Periodic save**: Saves every 15 minutes when context changes
- **Pre-compaction save**: Saves before context compaction
- **Session exit save**: Saves final checkpoint before session ends
- **Offline queue**: Preserves checkpoints when device is disconnected; retries on reconnection

Hermes compatibility is preserved through the existing
`clients/hermes_integration.py` module.

## MCP Registration

ESP Brain registers as an MCP server named `esp-brain` with each agent:

- **Codex**: `~/.codex/mcp.json` (Windows: `%USERPROFILE%\.codex\mcp.json`)
- **Claude Code**: `~/.config/claude-code/mcp.json` (Windows: `%USERPROFILE%\.config\claude-code\mcp.json`)
- **Hermes**: `~/.hermes/mcp/esp-brain.json` (Windows: `%USERPROFILE%\.hermes\mcp\esp-brain.json`)
- **Generic**: `~/.config/mcp/esp-brain.json` (Windows: `%USERPROFILE%\.config\mcp\esp-brain.json`)

The MCP server exposes five tools:

| Tool | Firmware Command | Description |
|------|-----------------|-------------|
| brain_context | client-context | Compile project context |
| brain_search | inbox-find | Find authorized records |
| brain_restore | client-restore | Restore a checkpoint |
| brain_save | client-checkpoint | Save a checkpoint |
| brain_contribute | wiki-add | Submit a source report |

Each tool enforces project-scoped authorization. Cross-project access returns
ERR 403. Invalid credentials return ERR 401.

## Automatic Lifecycle Integration

When hooks are installed, each agent automatically:

1. **Restores context** on session start (reads latest checkpoint)
2. **Saves checkpoints** after meaningful work (Write, Edit, apply_patch)
3. **Saves periodically** (every 15 minutes when context changes)
4. **Saves before compaction** (prevents context loss)
5. **Saves on session exit** (final checkpoint)
6. **Retries offline** (queues checkpoints when device is disconnected)

## Serial Device Detection

ESP Brain uses `serial.tools.list_ports` for cross-platform device detection:

| Platform | Device Pattern | Example |
|----------|---------------|---------|
| Windows | COM1–COM256 | `COM3`, `COM10`, `COM256` |
| macOS | /dev/cu.usbmodem* | `/dev/cu.usbmodemXXXX` |
| Linux | /dev/ttyUSB*, /dev/ttyACM* | `/dev/ttyUSB0`, `/dev/ttyACM0` |

The correct ESP32-S3 device is detected using hardware identifiers (VID/PID)
and name matching. An arbitrary serial device is never selected.

When opening or closing serial connections, RTS/DTR are left disabled to
prevent unintended ESP32-S3 hardware resets.

## Process Synchronization

ESP Brain uses `portalocker` for cross-platform interprocess locking
(Windows, macOS, Linux). The shared lock protects the entire serial
transaction across independent processes:

- Exclusive serial access
- Bounded lock acquisition (non-blocking)
- Safe release after exceptions
- Safe recovery after process termination
- No overlapping UART commands
- No response theft
- No duplicate writes
- No indefinite blocking

## Cross-Platform Project Memory Portability

The same physical ESP Brain device works when moved between Windows and macOS.
Project identity is repository-based (not path-dependent):

| macOS Path | Windows Path | Same Memory Scope? |
|------------|--------------|-------------------|
| `/Users/user/Documents/project` | `C:\Users\User\Documents\project` | Yes (same repo) |

To enroll a project explicitly, run setup in that project directory with a
unique project ID. Memory is not automatically captured for unrelated projects.

## Credential Provisioning

Each agent receives an independent credential:

1. The installer generates a 64-character hex token
2. Computes its SHA-256 digest locally
3. Provisions the digest via UART `client-grant` on the device
4. Stores the raw token in `~/.esp-brain/token.txt` (owner-only)

**On macOS and Linux:** File permissions are set to 0o600 (owner read/write only).

**On Windows:** File ACLs are restricted to the current user only using `icacls`
(removing inheritance, granting full control to the current user). This is the
Windows equivalent of 0o600 — `os.chmod` alone only sets read-only and does
not restrict read access by other users.

The raw token is never printed, logged, or committed. Old credentials are
rejected after rotation. Ordinary agents receive `read-contribute` (not admin)
privileges.

## Physical Verification

Before relying on ESP Brain, verify:

1. Device health: `health` command returns valid metrics
2. Authentication: Valid credential succeeds; invalid credential returns ERR 401
3. Checkpoint save: `brain_save` returns CHECKPOINT_SAVED with record ID
4. Checkpoint restore: `brain_restore` returns stored content
5. All five MCP tools: Each returns valid responses
6. Concurrent access: Two processes cannot corrupt each other's transactions
7. Reboot persistence: Checkpoints remain readable after device restart

## Cross-Platform Memory Transfer

To transfer memory between your Mac and Windows PC:

1. Save a checkpoint on macOS (e.g., "project status")
2. Safely disconnect ESP Brain from macOS
3. Connect ESP Brain to Windows 10
4. Run `python setup.py --doctor` to verify detection
5. Restore the same checkpoint via `brain_restore`
6. Continue the task and save an updated checkpoint
7. Disconnect from Windows and reconnect to macOS
8. Retrieve the Windows-created update

Project identity is repository-based, so the same project resolves to the same
memory scope regardless of host operating system.

## Troubleshooting

| Problem | Likely Cause | Solution |
|---------|--------------|----------|
| Device not found | USB not connected | Connect ESP32-S3 via USB OTG |
| No COM ports detected | Driver not installed | Install ESP32-S3 USB-to-UART driver |
| COM port above COM9 | Windows COM port enumeration | Supported — COM1-COM256 |
| ERR 401 | Invalid credential | Re-provision via client-grant |
| ERR 403 | Wrong project scope | Use correct project ID |
| ERR 503 | Storage unavailable | Connect USB drive to ESP32-S3 |
| Hooks not firing | Not trusted | Approve hooks in agent settings |
| Offline queue full | Device disconnected | Reconnect and run --repair |
| Python 3.14 import error | cryptography incompatibility | Use Python 3.11 or 3.12 |

## Configuration Removal

**macOS / Linux:**
```bash
python3 setup.py --uninstall
```

**Windows:**
```cmd
python setup.py --uninstall
```

This removes configuration, credentials, hooks, and MCP registration. Device
memory (checkpoints on the USB drive) is preserved unless explicitly erased.

## Security Requirements

- Never store credentials in version control
- Token files are owner-only (0o600 on Unix; current-user-only ACLs on Windows)
- Admin privileges are never granted to ordinary agents
- Administrative UART commands are not exposed through MCP
- No TLS/wireless development in V1.1
- No storage erasure without explicit user action

## License

Apache-2.0. See LICENSE and NOTICE.
