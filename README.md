# ESP Brain

ESP Brain is a provider-independent personal AI memory and knowledge appliance
for ESP32-S3. It provides persistent context checkpoints, scoped authorization,
and cross-agent memory — without requiring any external inference provider.

## Quick Start (Agent-Assisted Installation)

The fastest way to get ESP Brain running is to let your AI agent set it up:

```bash
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
```

Then tell your AI agent (Codex, Claude Code, or Hermes):

> "Set up ESP Brain and enable automatic memory."

The agent will read [AGENTS.md](AGENTS.md), run the installer, provision
credentials, configure MCP, install lifecycle hooks, and verify everything
works with `python3 setup.py --doctor`.

## Supported AI Agents

| Agent | Automatic Save | Automatic Restore | Setup Command |
|-------|---------------|-------------------|---------------|
| Codex | ✅ Native hooks | ✅ Native hooks | `python3 setup.py --agent codex` |
| Claude Code | ✅ Native hooks | ✅ Native hooks | `python3 setup.py --agent claude` |
| Hermes | ✅ Python module | ✅ Python module | `python3 setup.py --agent hermes` |

## What Gets Installed

When you run `python3 setup.py`:

1. **Device endpoint and certificate** — Connect to your ESP32-S3
2. **Client credentials** — Provisioned via `client-grant` on the device
   (UART only; never stored in logs or version control)
3. **MCP server registration** — `esp-brain` tool exposed to your agent
4. **Lifecycle hooks** — Automatic save/restore on session events
5. **Project isolation** — Separate memory scope per project

## Hardware Requirements

| Component | Requirement |
|-----------|-------------|
| Microcontroller | ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM) |
| Storage | FAT32 USB drive on ESP32-S3 USB OTG port |
| Host | macOS or Linux (Python 3.8+) |
| Serial | /dev/cu.usbmodem* (macOS) or /dev/ttyUSB* (Linux) |

## Supported Platforms

- **macOS**: Fully supported (tested on Apple Silicon M4 Pro)
- **Linux**: Supported (tested on Debian)
- **Windows**: Not yet supported

## Build and Test (Development Mode)

If you're modifying ESP Brain firmware or host code:

```bash
# Install ESP-IDF v5.5.6
. /path/to/esp-idf/export.sh

# Build firmware
idf.py -C firmware set-target esp32s3
idf.py -C firmware build

# Flash
idf.py -C firmware -p /dev/cu.usbmodemXXXX flash

# Run host tests
sh tests/host/run.sh
sh tests/host/run_inference.sh "$IDF_PATH"

# Run Python tests
python3 -m pip install -r clients/requirements.txt
python3 -m unittest discover -s tests/host -p 'test_*.py'
```

## Authorized Client Access

Each AI agent needs provisioned credentials on the device:

```bash
# On the ESP32-S3 (UART):
client-grant <agent-name> <project> read-contribute <sha256_digest>
```

Credentials are never printed, logged, or committed. Ordinary agents receive
`read-contribute` privileges (not admin).

## MCP Tools

Once configured, your agent can use:

| Tool | Firmware Command | Description |
|------|-----------------|-------------|
| brain_context | client-context | Compile project context |
| brain_search | inbox-find | Find authorized records |
| brain_restore | client-restore | Restore a checkpoint |
| brain_save | client-checkpoint | Save a checkpoint |
| brain_contribute | wiki-add | Submit a source report |

## Automatic Memory

When lifecycle hooks are installed, your agent automatically:

- **Restores context** on session start
- **Saves checkpoints** after meaningful work
- **Saves periodically** (every 15 min when context changes)
- **Saves before compaction** and session exit
- **Retries offline** when the device reconnects

## Project Isolation

Each project has its own memory scope. Set up ESP Brain in each project
directory with a unique project ID. Projects don't share checkpoints unless
explicitly configured with the same project ID.

## Security

- Credentials stored in `~/.esp-brain/token.txt` (owner-only, 0o600)
- Each agent gets independent, least-privilege credentials
- Admin UART commands are never exposed through MCP
- Invalid credentials: ERR 401; wrong project scope: ERR 403
- No TLS/wireless development in V1.1
- No storage erasure without explicit user action

## Known Limitations

| Limitation | Details |
|------------|---------|
| Windows | Not yet supported |
| 24-hour stability | Bounded run tested; full 24-hour pending |
| Physical full-vault test | Limited by UART throughput |
| Physical encrypted restore | Unverified — no second USB drive |
| Off-network VPN | Unverified — no gateway |

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).

## Links

- **Repository:** https://github.com/dhruvchhabra29/ESP-Brain
- **Release v1.0.0:** https://github.com/dhruvchhabra29/ESP-Brain/releases/tag/v1.0.0
- **Release v0.1.0-alpha:** https://github.com/dhruvchhabra29/ESP-Brain/releases/tag/v0.1.0-alpha
- **Issues:** https://github.com/dhruvchhabra29/ESP-Brain/issues
