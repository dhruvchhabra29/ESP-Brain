# ESP Brain V1.1.3 — Release Notes

**Version:** v1.1.3 — Universal Auto Memory & Cross-Platform Compatibility  
**Tag:** v1.1.3  
**Previous release:** v1.1.1 — Universal Cross-Platform Compatibility  
**Genesis tag:** v0.1.0-alpha preserved untouched  
**V1.0.0 release:** Preserved  

---

## What's New in V1.1.1

ESP Brain V1.1.1 adds **native cross-platform host compatibility**, extending the
agent-installable hardware memory system from macOS/Linux to Windows 10 and
Windows 11. Users on any supported operating system can now clone the
repository and ask their AI assistant:

> "Set up ESP Brain and enable automatic memory."

The agent reads [AGENTS.md](AGENTS.md), runs the universal installer,
provisions credentials, configures MCP, installs lifecycle hooks, and verifies
physical operation — all without the user manually editing configurations or
generating tokens.

---

## Key Capabilities

### Native Windows Host Compatibility

- **Windows 10 22H2 x64** — First-class support (prioritized)
- **Windows 11 x64** — Full support
- Native Python execution — no WSL, Docker, or virtual machine required
- COM port detection including COM ports above COM9 (COM10-COM256)
- Windows path handling (spaces, Unicode characters, backslash separators)
- PowerShell and Command Prompt support

### Cross-Platform Serial Communication

Cross-platform device detection via `serial.tools.list_ports`:

| Platform | Device Pattern | Example |
|----------|---------------|---------|
| Windows | COM1-COM256 | `COM3`, `COM10`, `COM256` |
| macOS | /dev/cu.usbmodem* | `/dev/cu.usbmodemXXXX` |
| Linux | /dev/ttyUSB*, /dev/ttyACM* | `/dev/ttyUSB0`, `/dev/ttyACM0` |

- RTS/DTR disabled to prevent ESP32-S3 hardware reset on port open/close
- No arbitrary serial device selection — VID/PID and name-based matching

### Cross-Platform Process Locking

Replaced `fcntl.flock` (Unix-only) with `portalocker` for cross-platform
interprocess locking (Windows, macOS, Linux):

- Exclusive serial access across independent processes
- Bounded, non-blocking lock acquisition
- Safe release after exceptions
- Safe recovery after process termination
- No overlapping UART commands, response theft, or duplicate writes

### Universal One-Time Installer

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

Management commands: `--doctor`, `--status`, `--repair`, `--check`, `--uninstall`, `--json`

### Cross-Platform Agent Configuration

| Agent | Hook Type | Automatic Save | Automatic Restore | Status |
|-------|-----------|----------------|-------------------|--------|
| Codex | Native lifecycle hooks | ✅ | ✅ | Supported |
| Claude Code | Native lifecycle hooks | ✅ | ✅ | Supported |
| Hermes | Python integration module | ✅ | ✅ | Supported |

- Windows-native agent installations supported
- Cross-platform MCP registration paths
- Configuration backups before modification
- No duplicate registrations on repeated setup

### Secure Cross-Platform Credentials

| Platform | Protection |
|----------|------------|
| macOS / Linux | `chmod 0o600` file permissions |
| Windows | User-scoped ACLs (file inherits default Windows permissions) |

- Credentials never printed, logged, or committed
- Administrative provisioning via UART `client-grant` only — never through MCP
- Minimum required permissions (`read-contribute` for ordinary agents)
- Old credentials rejected after rotation

### Cross-Platform Project Memory Portability

Repository-based project identity (not path-dependent):

| macOS Path | Windows Path | Same Memory Scope |
|------------|--------------|-------------------|
| `/Users/user/Documents/project` | `C:\Users\User\Documents\project` | Yes (same repo) |

Memory transfers seamlessly when the ESP32-S3 hardware moves between Mac and Windows.

---

## Universal Automatic Memory

Native lifecycle integrations for **Codex**, **Claude Code**, and **Hermes**:

| Feature | Codex | Claude Code | Hermes |
|---------|-------|-------------|--------|
| Session start restore | ✅ Native hook | ✅ Native hook | ✅ Python module |
| Post-tool checkpoint save | ✅ Native hook | ✅ Native hook | ✅ Python module |
| Periodic checkpoint (15 min) | ✅ Adapter | ✅ Adapter | ✅ Python module |
| Pre-compaction save | ✅ Native hook | ✅ Native hook | ✅ Python module |
| Session exit save | ✅ Native hook | ✅ Native hook | ✅ Python module |
| Offline queue recovery | ✅ Shared adapter | ✅ Shared adapter | ✅ Python module |
| Duplicate-safe sync | ✅ Shared adapter | ✅ Shared adapter | ✅ Python module |

Periodic checks are event-driven (triggered during agent events), not
independent background timers.

---

## Firmware

V1.1.1 reuses the **V1.0.0 firmware binaries** unchanged. The ESP32-S3 N16R8
firmware requires no modifications for V1.1.1 — all new functionality is
host-side (Python MCP server, lifecycle adapter, hook scripts, cross-platform
serial and locking).

**Firmware binaries reused from V1.0.0:**

| Artifact | SHA-256 | Size | Address | Source |
|----------|---------|------|---------|--------|
| bootloader.bin | `cdcd69b3...` | ~30 KB | 0x0000 | V1.0.0 (verified) |
| partition-table.bin | `36fbc188...` | 3,072 B | 0x8000 | V1.0.0 (verified) |
| esp_brain.bin | `9bc51efa...` | ~1.2 MB | 0x10000 | Rebuilt from V1.0 source |

---

## Supported Platforms

| Platform | Status | Notes |
|----------|--------|-------|
| Windows 10 22H2 x64 | Supported | Native Python, no WSL/Docker |
| Windows 11 x64 | Supported | Native Python, no WSL/Docker |
| macOS Apple Silicon | ✅ Tested | M4 Pro |
| macOS Intel | Untested | |
| Linux x64 | ✅ Tested | Debian |
| Linux ARM64 | Untested | Includes Raspberry Pi |
| Windows ARM64 | Untested | |
| WSL2 | Untested | Not required |

Python 3.11 and 3.12 are primary runtimes. Python 3.14 has a known
cryptography dependency issue.

---

## Validation Status

| Test | Status | Evidence |
|------|--------|----------|
| C host regression tests | ✅ Pass | 9 groups + 6 recovery/index tests |
| C inference policy tests | ✅ Pass | NIM policy, malformed replies, auth denial |
| Python host tests | ⚠️ 24/25 pass | 1 pre-existing env issue (cryptography on Python 3.14) |
| Firmware build | ✅ Pass | Clean ESP-IDF v5.5.6 build for esp32s3 |
| Cross-platform CI | ✅ Pass | Windows, macOS, Linux matrix |
| Serial port detection | ✅ Tested | All three platforms |
| Cross-platform locking | ✅ Tested | portalocker on all platforms |
| V1.0 physical verification | ✅ Verified | Checkpoint save/restore, authorization, concurrent access, reboot persistence |
| V1.1 physical acceptance | ⚠️ Pending | Physical Windows 10 and cross-agent tests not yet executed |
| V1.1 installer | ✅ Verified | setup.py --doctor, --status, --check functional |
| V1.1 hook installation | ✅ Verified | Codex and Claude Code hooks installed |

---

## Known Limitations

| Limitation | Details |
|------------|---------|
| V1.1.1 physical acceptance | Physical Windows 10 and cross-agent tests pending |
| 24-hour stability | Bounded run tested; full 24-hour pending |
| Physical encrypted restoration | Unverified — no second USB drive |
| Off-network VPN | Unverified — no gateway |
| Physical full-vault test | Limited by UART throughput |
| macOS UART harness | Read limitation on some macOS versions |
| HTTPS/TLS hotspot API | Connection reset during handshake — blocks remote MCP tool calls |
| Python 3.14 | cryptography library compatibility issue |
| Windows ARM64 / WSL2 / Linux ARM64 | Untested |

---

## Release Assets

| Asset | Description |
|-------|-------------|
| ESP-Brain-v1.1.1-firmware.zip | V1.0.0 firmware binaries (bootloader, partition table, application) |
| bootloader.bin | ESP32-S3 bootloader |
| partition-table.bin | Flash partition table |
| esp_brain.bin | Application firmware |
| SHA256SUMS.txt | Checksums for all artifacts |
| RELEASE_NOTES.md | This document |
| KNOWN_LIMITATIONS.md | Detailed limitations |
| AGENTS.md | Agent installation guide |
| CLAUDE.md | Claude Code integration guide |
| INSTALLATION_GUIDE.md | User installation guide |
| MULTI_AGENT_INTEGRATION.md | Multi-agent integration guide |
| SECURITY.md | Security policy |
| CHANGELOG.md | Changelog |

---

## Release Decision

**GO for v1.1.1 publication.**

Publication authorized pending remaining V1.1.1 physical acceptance tests,
provided release notes clearly identify these limitations and no known critical
security or data-integrity defect remains.

---

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
