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
works with `python3 setup.py --doctor` (macOS/Linux) or `python setup.py --doctor` (Windows).

## Supported AI Agents

| Agent | Automatic Save | Automatic Restore | Setup Command |
|-------|---------------|-------------------|---------------|
| Codex | ✅ Native hooks | ✅ Native hooks | `python3 setup.py --agent codex` |
| Claude Code | ✅ Native hooks | ✅ Native hooks | `python3 setup.py --agent claude` |
| Hermes | ✅ Python module | ✅ Python module | `python3 setup.py --agent hermes` |

## What Gets Installed

When you run `python3 setup.py` (macOS/Linux) or `python setup.py` (Windows):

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
| Host | Windows 10/11, macOS (Apple Silicon and Intel), Linux x64/ARM64 |
| Serial | COM ports (Windows), /dev/cu.usbmodem* (macOS), /dev/ttyUSB*/ttyACM* (Linux) |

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
| WSL2 | Untested | |

## Build and Test (Development Mode)

If you're modifying ESP Brain firmware or host code:

```bash
# Install ESP-IDF v5.5.6
. /path/to/esp-idf/export.sh

# Build firmware
idf.py -C firmware set-target esp32s3
idf.py -C firmware build

# Flash (use correct serial port for your OS)
idf.py -C firmware -p /dev/cu.usbmodemXXXX flash   # macOS
idf.py -C firmware -p /dev/ttyUSB0 flash            # Linux
idf.py -C firmware -p COM3 flash                    # Windows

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

## Cross-Platform Memory Portability

The same physical ESP Brain device works when moved between Windows and macOS.
Project identity is repository-based (not path-dependent), so a project at:

- `/Users/user/Documents/project` (macOS)
- `C:\Users\User\Documents\project` (Windows)

resolves to the same approved memory scope when they represent the same
repository or configured project.

## Project Isolation

Each project has its own memory scope. Set up ESP Brain in each project
directory with a unique project ID. Projects don't share checkpoints unless
explicitly configured with the same project ID.

## Security

- Credentials stored in `~/.esp-brain/token.txt` (owner-only: 0o600 on Unix;
  user-scoped ACLs on Windows)
- Each agent gets independent, least-privilege credentials
- Admin UART commands are never exposed through MCP
- Invalid credentials: ERR 401; wrong project scope: ERR 403
- No TLS/wireless development in V1.1
- No storage erasure without explicit user action

## Known Limitations

| Limitation | Details |
|------------|---------|
| 24-hour stability | Bounded run tested; full 24-hour pending |
| Physical encrypted restore | Unverified — no second USB drive |
| Off-network VPN | Unverified — no gateway |
| Physical Windows 10 testing | Pending — requires owner's Windows 10 PC |

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).

## Links

- **Repository:** https://github.com/dhruvchhabra29/ESP-Brain
- **Release v1.1.3:** https://github.com/dhruvchhabra29/ESP-Brain/releases/tag/v1.1.3
- **Release v1.1.1:** https://github.com/dhruvchhabra29/ESP-Brain/releases/tag/v1.1.1
- **Release v1.1.0:** https://github.com/dhruvchhabra29/ESP-Brain/releases/tag/v1.1.0
- **Release v1.0.0:** https://github.com/dhruvchhabra29/ESP-Brain/releases/tag/v1.0.0
- **Release v0.1.0-alpha:** https://github.com/dhruvchhabra29/ESP-Brain/releases/tag/v0.1.0-alpha
- **Issues:** https://github.com/dhruvchhabra29/ESP-Brain/issues
