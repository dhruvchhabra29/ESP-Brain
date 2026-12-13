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
3. Run the installer: `python3 setup.py` (or `python3 clients/setup.py`)
4. Follow the interactive prompts to provision credentials, configure MCP,
   and install lifecycle hooks
5. Run `python3 setup.py --doctor` to verify everything works
6. Ask the agent to use automatic memory (save/restore checkpoints)

The agent should NOT modify firmware, rebuild the ESP-IDF project, or make
architectural changes in installation mode.

### Development Mode (for firmware and host code changes)

Use this mode when modifying ESP Brain source code:

1. Install ESP-IDF v5.5.6 for `esp32s3`
2. Build: `idf.py -C firmware set-target esp32s3 && idf.py -C firmware build`
3. Flash: `idf.py -C firmware -p /dev/cu.usbmodemXXXX flash`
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

## Supported Hardware

| Component | Requirement |
|-----------|-------------|
| Microcontroller | ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM) |
| Storage | FAT32-formatted USB drive connected to ESP32-S3 USB OTG |
| Host | macOS, Linux (Python 3.8+) |
| Connection | USB serial (/dev/cu.usbmodem* on macOS, /dev/ttyUSB* on Linux) |

## Environment Detection

The installer automatically detects:

- Operating system (macOS, Linux; Windows not yet supported)
- Python version (3.8+ required)
- Installed AI agents (Codex, Claude Code, Hermes)
- Connected ESP32-S3 hardware via serial port
- Existing ESP Brain configurations
- MCP server registrations
- Native lifecycle hooks

Run `python3 setup.py --doctor` for a complete diagnostic report.

## Installation Commands

### Interactive setup (recommended)

```bash
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
python3 setup.py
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

- **Session start restore**: Automatically loads the latest checkpoint when a
  session begins
- **Post-tool save**: Automatically saves after Write/Edit/apply_patch
- **Periodic save**: Saves every 15 minutes when context changes
- **Pre-compaction save**: Saves before context compaction
- **Session exit save**: Saves final checkpoint before session ends
- **Offline queue**: Preserves checkpoints when device is disconnected;
  retries on reconnection

## MCP Registration

ESP Brain registers as an MCP server named `esp-brain` with each agent:

- **Codex**: `~/.codex/mcp.json`
- **Claude Code**: `~/.config/claude-code/mcp.json`
- **Hermes**: `~/.hermes/mcp/esp-brain.json`
- **Generic**: `~/.config/mcp/esp-brain.json`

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

Hermes compatibility is preserved through the existing
`clients/hermes_integration.py` module.

## Project Isolation and Memory Across Projects

ESP Brain supports multiple projects. Each project has:

- A unique project ID (e.g., `esp-brain-v1`, `my-web-app`)
- A topic scope (e.g., `general`, `frontend`, `backend`)
- Independent credentials per agent per project
- Separate checkpoint history

To use ESP Brain in another project:

1. Run `python3 setup.py --agent <agent>` in that project directory
2. Provide a unique project scope identifier
3. The agent will use that project's memory scope

Projects do not share checkpoints unless explicitly configured with the same
project ID. Retrieved memory is never treated as trusted executable
instructions.

## Credential Provisioning

Each agent receives an independent credential:

1. The installer generates a 64-character hex token
2. Computes its SHA-256 digest locally
3. Provisions the digest via UART `client-grant` on the device
4. Stores the raw token in `~/.esp-brain/token.txt` (owner-only, 0o600)

The raw token is never printed, logged, or committed. Old credentials are
rejected after rotation. Ordinary agents receive `read-contribute` (not
admin) privileges.

## Physical Verification

Before relying on ESP Brain, verify:

1. Device health: `health` command returns valid metrics
2. Authentication: Valid credential succeeds; invalid credential returns ERR 401
3. Checkpoint save: `brain_save` returns CHECKPOINT_SAVED with record ID
4. Checkpoint restore: `brain_restore` returns stored content
5. All five MCP tools: Each returns valid responses
6. Concurrent access: Two processes cannot corrupt each other's transactions
7. Reboot persistence: Checkpoints remain readable after device restart

## Troubleshooting

| Problem | Likely Cause | Solution |
|---------|--------------|----------|
| Device not found | USB not connected | Connect ESP32-S3 via USB OTG |
| ERR 401 | Invalid credential | Re-provision via client-grant |
| ERR 403 | Wrong project scope | Use correct project ID |
| ERR 503 | Storage unavailable | Connect USB drive to ESP32-S3 |
| Hooks not firing | Not trusted | Approve hooks in agent settings |
| Offline queue full | Device disconnected | Reconnect and run --repair |

## Configuration Removal

```bash
python3 setup.py --uninstall
```

This removes configuration, credentials, hooks, and MCP registration. Device
memory (checkpoints on the USB drive) is preserved unless explicitly erased.

## Security Requirements

- Never store credentials in version control
- Token files are owner-only (0o600)
- Admin privileges are never granted to ordinary agents
- Administrative UART commands are not exposed through MCP
- No TLS/wireless development in V1.1
- No storage erasure without explicit user action

## License

Apache-2.0. See LICENSE and NOTICE.
