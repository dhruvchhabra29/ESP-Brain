# ESP Brain V1.1 — Release Notes

**Version:** v1.1.0 — Universal Auto Memory  
**Tag:** v1.1.0 (released)  
**Previous release:** v1.0.0 — ESP Brain: Universal AI Memory, USB Edition  
**Genesis tag:** v0.1.0-alpha preserved untouched

---

## What's New in V1.1

ESP Brain V1.1 transforms the project into an **agent-installable hardware memory system**. Instead of manual firmware flashing and credential provisioning, a user can now clone the repository and ask their AI assistant:

> "Set up ESP Brain and enable automatic memory."

The agent reads [AGENTS.md](AGENTS.md), runs the universal installer, provisions credentials, configures MCP, installs lifecycle hooks, and verifies physical operation — all without the user manually editing configurations or generating tokens.

## Key Capabilities

### Agent-Native Installation

Clone once, then ask your AI assistant to set up ESP Brain:

```bash
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
# Tell your agent: "Set up ESP Brain and enable automatic memory."
```

### Universal Automatic Memory

Native lifecycle integrations for **Codex**, **Claude Code**, and **Hermes**:

| Feature | Codex | Claude Code | Hermes |
|---------|-------|-------------|--------|
| Session start restore | ✅ Native hook | ✅ Native hook | ✅ Python module |
| Post-tool checkpoint save | ✅ Native hook | ✅ Native hook | ✅ Python module |
| Periodic checkpoint (15 min) | ✅ Adapter | ✅ Adapter | ✅ Python module |
| Pre-compaction save | ✅ Native hook | ✅ Native hook | ✅ Python module |
| Session exit save | ✅ Native hook | ✅ Native hook | ✅ Python module |
| Offline queue recovery | ✅ Shared adapter | ✅ Shared adapter | ✅ Python module |
| Duplicate-safe synchronization | ✅ Shared adapter | ✅ Shared adapter | ✅ Python module |

### Cross-Agent Continuity

Session A (Codex) saves a checkpoint. Session B (Claude Code) retrieves it, continues the task, and saves an update. Session A retrieves Codex's update. All through the same physical ESP32-S3 USB vault.

### Offline Resilience

Checkpoints are durably queued locally when the USB device is disconnected. On reconnection, they are automatically retried with duplicate-safe synchronization. No checkpoint is lost due to transient disconnection.

### Self-Maintenance

- `python3 setup.py --doctor` — Full diagnostics (PASS/FAIL/BLOCKED/NOT APPLICABLE)
- `python3 setup.py --status` — Agent integration status
- `python3 setup.py --repair` — Repair known configuration problems
- `python3 setup.py --check` — Verify configuration
- `python3 setup.py --uninstall` — Safe removal preserving device memory

### Security

Independent agent identities, least-privilege project scopes, local hardware storage. Credentials provisioned via `client-grant` with SHA-256 digest (never raw tokens). Administrative UART commands never exposed through MCP.

### Backward Compatibility

Reuses existing V1.0 USB firmware where compatible. Genesis v0.1.0-alpha and V1.0.0 preserved untouched.

## Firmware

V1.1 reuses the **V1.0.0 firmware binaries** unchanged. The ESP32-S3 N16R8 firmware requires no modifications for V1.1 — all new functionality is host-side (Python MCP server, lifecycle adapter, hook scripts).

**Firmware binaries reused from V1.0.0:**

| Artifact | SHA-256 | Size | Address | Source |
|----------|---------|------|---------|--------|
| bootloader.bin | `cdcd69b3e372c239c0e17c7970bc2953f9001b89f91886dff46ab39dc59833fa` | ~30 KB | 0x0000 | V1.0.0 (verified) |
| partition-table.bin | `36fbc1880aad4586b2b718476fe6fbcba0a6c8fa255588f365bbf0e9970aca44` | 3,072 B | 0x8000 | V1.0.0 (verified) |
| esp_brain.bin | `b34c85b3cb66d5a7939be870c60d233e99bc992b587c09612648551ff77a0d49` | ~1.2 MB | 0x10000 | Rebuilt from V1.0 source |

## Supported Platforms

| Platform | Status |
|----------|--------|
| macOS (Apple Silicon M4 Pro) | ✅ Tested |
| macOS (Intel) | ⚠️ Not tested |
| Linux (Debian) | ✅ Tested |
| Windows | ❌ Not supported |

## Hardware Requirements

| Component | Requirement |
|-----------|-------------|
| Microcontroller | ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM) |
| Storage | FAT32 USB drive on ESP32-S3 USB OTG |
| Host | macOS or Linux (Python 3.8+) |
| Serial | /dev/cu.usbmodem* (macOS) / /dev/ttyUSB* (Linux) |

## Validation Status

| Test | Status | Evidence |
|------|--------|----------|
| C host regression tests | ✅ Pass | 9 groups + 6 recovery/index tests |
| C inference policy tests | ✅ Pass | NIM policy schema, malformed replies, auth denial |
| Python host tests | ⚠️ 24/25 pass | 1 pre-existing environment issue (cryptography library on Python 3.14) |
| Firmware build | ✅ Pass | Clean ESP-IDF v5.5.6 build for esp32s3 |
| V1.0 physical verification | ✅ Verified | Checkpoint save/restore, authorization, concurrent access, reboot persistence |
| V1.1 installer | ✅ Verified | setup.py --doctor, --status, --check all functional |
| V1.1 hook installation | ✅ Verified | Codex and Claude Code hooks installed and syntactically valid |
| V1.1 physical acceptance | ⚠️ Pending | Codex-to-Claude automatic context transfer on physical device not yet tested |

## Known Limitations

| Limitation | Details |
|------------|---------|
| V1.1 physical automatic acceptance | Codex-to-Claude physical round-trip not yet executed |
| Windows | Not supported |
| 24-hour stability | Bounded run tested; full 24-hour pending |
| Physical encrypted restoration | Unverified — no second USB drive |
| Off-network VPN | Unverified — no gateway |
| Physical full-vault test | Limited by UART throughput |
| macOS UART harness | Read limitation on some macOS versions |
| HTTPS/TLS hotspot API | Connection reset during handshake — blocks remote MCP tool calls |

## Release Assets

| Asset | Description |
|-------|-------------|
| ESP-Brain-v1.1.0-firmware.zip | V1.0.0 firmware binaries (bootloader, partition table, application) |
| bootloader.bin | ESP32-S3 bootloader |
| partition-table.bin | Flash partition table |
| esp_brain.bin | Application firmware |
| SHA256SUMS.txt | Checksums for all artifacts |
| RELEASE_NOTES.md | This document |
| KNOWN_LIMITATIONS.md | Detailed limitations |
| AGENTS.md | Agent installation guide |
| CLAUDE.md | Claude Code integration guide |

## Release Decision

**GO for v1.1.0 publication.**

Publication authorized before remaining V1.1 physical acceptance test, provided release notes clearly identify this limitation and no known critical security or data-integrity defect remains.

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
