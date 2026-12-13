# Claude Code — ESP Brain Integration

ESP Brain is a provider-independent personal AI memory appliance for ESP32-S3.
This file directs Claude Code to the ESP Brain installation guide and
automatic memory integration.

## Quick Start

1. Clone the repository:
   ```bash
   git clone https://github.com/dhruvchhabra29/ESP-Brain
   cd ESP-Brain
   ```
2. Run the installer:
   ```bash
   # macOS / Linux:
   python3 setup.py
   # Windows:
   python setup.py
   ```
3. Follow the prompts to provision credentials, configure MCP, and install
   Claude Code native hooks.
4. Verify: `python3 setup.py --doctor` (macOS/Linux) or `python setup.py --doctor` (Windows)

## What Gets Installed

When you run `python3 setup.py` and select Claude Code:

- **MCP server**: Registered in `~/.config/claude-code/mcp.json` as `esp-brain`
  - Exposes 5 tools: `brain_context`, `brain_search`, `brain_restore`,
    `brain_save`, `brain_contribute`
- **Native hooks**: Installed in `~/.config/claude-code/.claude/hooks/esp_brain/`
  - `SessionStart`: Restores latest checkpoint on session start
  - `Stop`: Saves final checkpoint on session exit
  - `PostToolUse` (Write/Edit/apply_patch): Saves checkpoint after edits
  - `PreCompact`: Saves before context compaction
  - `SubagentStop`: Saves when a subagent completes
  - `UserPromptSubmit`: Restores context on new prompt
- **Settings**: Written to `~/.config/claude-code/settings.local.json`

## How Automatic Memory Works

Once configured, Claude Code automatically:

1. **On session start**: Restores the latest checkpoint from ESP Brain.
   You see the restored context and continue from where the previous session
   left off.
2. **After meaningful edits**: Saves a checkpoint when you use Write, Edit, or
   apply_patch (change-aware: only saves when context meaningfully changes).
3. **Periodically**: Saves every 15 minutes when context changes.
4. **Before compaction**: Saves before Claude Code compacts context.
5. **On session exit**: Saves a final checkpoint.
6. **On reconnection**: Retries any checkpoints queued while the device was
   disconnected.

## Manual Commands

You can also run the installer directly:

```bash
# macOS / Linux:
# Check current status
python3 setup.py --status

# Run self-diagnostics
python3 setup.py --doctor

# Repair configuration problems
python3 setup.py --repair

# Remove ESP Brain configuration
python3 setup.py --uninstall
```

```cmd
# Windows:
# Check current status
python setup.py --status

# Run self-diagnostics
python setup.py --doctor

# Repair configuration problems
python setup.py --repair

# Remove ESP Brain configuration
python setup.py --uninstall
```

## MCP Tools Available to Claude Code

Once configured, you can invoke these MCP tools:

| Tool | Description |
|------|-------------|
| brain_context | Compile evidence-linked project context |
| brain_search | Find authorized inbox or wiki records |
| brain_restore | Restore a saved project checkpoint |
| brain_save | Save a context checkpoint to durable storage |
| brain_contribute | Submit a source report with durable receipt |

## Project Isolation

Each project has its own memory scope. When you set up ESP Brain in a new
project directory, it creates a separate project ID. Checkpoints from one
project are not visible in another unless you explicitly use the same project
scope.

## Security

- Credentials are stored in `~/.esp-brain/token.txt` (owner-only, 0o600)
- Each agent gets independent, least-privilege credentials
- Administrative UART commands are never exposed through MCP
- Invalid credentials return ERR 401; wrong project scope returns ERR 403

## Preserving Existing Configuration

The installer backs up existing configuration files before modifying them and
merges ESP Brain settings without overwriting unrelated MCP servers, hooks,
or instructions.

## References

- [AGENTS.md](AGENTS.md) — Canonical installation and development guide
- [README.md](README.md) — Project overview and hardware requirements
- [RELEASE_NOTES.md](RELEASE_NOTES.md) — Release information and known
  limitations
- [KNOWN_LIMITATIONS.md](KNOWN_LIMITATIONS.md) — Current limitations
