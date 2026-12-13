# ESP Brain setup

ESP Brain firmware and host clients are under active development. Review [README.md](README.md), [tests/RELEASE.md](tests/RELEASE.md), and [RELEASE_REPORT.md](RELEASE_REPORT.md) for current status.

**Current Release:** v1.0.0 — Release Candidate

**Status:** NO-GO for stable publication — all software gates verified, 24-hour stability test pending. Physical encrypted restoration, off-network VPN access, and power measurements remain unverified.

## Unified installation: `esp-brain setup` (conceptual workflow)

The `esp-brain setup` command provides a single installation workflow:

1. **Device endpoint configuration** — Set the ESP32-S3 hotspot endpoint (default `https://192.168.4.1`) and serial port for UART access
2. **HTTPS certificate verification** — Provision the device certificate or issuing CA as `--trust`
3. **Scoped client provisioning** — Register each agent with per-project permissions (READ, CONTRIBUTE, MAINTAIN, ADMIN) via `client-grant`
4. **Project selection** — Choose the active project for each client session
5. **Agent detection** — Detect installed AI assistants (Codex, Hermes, Claude Code) and their supported hooks
6. **Agent configuration** — Register MCP stdio server or SDK client for each detected agent
7. **Automatic checkpoint preferences** — Configure session-startup restore, periodic checkpointing (~15 min), pre-compaction save, pre-termination save
8. **Connection testing** — Verify device reachability, credential validation, and read/write access
9. **Safe configuration backups** — Back up client configurations and tokens before modification
10. **Uninstallation** — Remove client registrations, revoke credentials, restore prior agent configurations

Configuration files are never overwritten without owner approval. No API keys, passwords, or authentication tokens are saved by ESP Brain.

The standalone `brain_agent_memory.py` helper does not yet restore persisted ESP memory.

## Requirements

- ESP32-S3 N16R8 with supported USB-host power and wiring.
- Spare FAT32 drive for synthetic tests.
- ESP-IDF v5.5.6 and Python 3.9 or newer.

## Build and Test

Activate ESP-IDF and run these commands from the repository root:

```sh
. /path/to/esp-idf/export.sh
idf.py -C firmware set-target esp32s3
idf.py -C firmware build
sh tests/host/run.sh
sh tests/host/run_inference.sh "$IDF_PATH"
python3 -m pip install -r clients/requirements.txt
python3 -m unittest discover -s tests/host -p 'test_*.py'
```

To flash, first select the board's actual serial port and use a spare drive:

```sh
idf.py -C firmware -p PORT flash
python3 tests/hardware/vault_workflow.py --port PORT
```

## Scoped host clients

See [clients/README.md](clients/README.md) for TLS certificate setup, scoped credentials, reviewed report contributions, backup tools and MCP use. Commercial assistant history must be exported through supported features and selected by the user. The clients do not collect complete histories automatically.

## Platform notes

ESP-IDF installation and shell commands in this guide target macOS/Linux shells. Windows users need an ESP-IDF Windows environment or WSL2 with USB serial forwarding configured. Choose a platform-specific COM or serial device for flashing and hardware tests. Bash setup scripts are not native Windows installers.

The live FAT32 vault is plaintext by default. Optional sealed storage and encrypted host snapshots require their separate keys and recovery checks. Keep credentials, keys and personal data outside the repository. The WireGuard component is currently a stub.

## Release Artifacts

Pre-built firmware binaries for v0.1.0-alpha are available in the [GitHub Release](https://github.com/dhruvchhabra29/ESP-Brain/releases/tag/v0.1.0-alpha):

- `bootloader.bin` — SHA256: `91b0825e8488f85bb1b9d4e6b43182cfff51565cde9ae248a66b238a3e319bbc`
- `partition-table.bin` — SHA256: `36fbc1880aad4586b2b718476fe6fbcba0a6c8fa255588f365bbf0e9970aca44`
- `esp_brain.bin` — SHA256: `a15b6de88b9a85d5ab52a2155788aad58e094d2a3b55ead3e618a4ebf7644115`

## Release Verification

```sh
# Verify checksums
sha256sum bootloader.bin partition-table.bin esp_brain.bin
```

### Flash with Pre-built Binaries

```sh
esptool.py --chip esp32s3 --port /dev/ttyUSB0 --baud 921600 \
  write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB \
  0x0 bootloader.bin \
  0x10000 esp_brain.bin \
  0x8000 partition-table.bin
```

### Verify After Flash

```sh
esptool.py --chip esp32s3 --port /dev/ttyUSB0 --baud 921600 \
  read_flash 0x00000 20528 bootloader_readback.bin
sha256sum bootloader.bin bootloader_readback.bin
```