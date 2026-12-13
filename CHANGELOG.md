# Changelog

All notable changes to ESP Brain will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [v1.1.3] — 2026-12-13 — Universal Auto Memory & Cross-Platform Compatibility

### Added
- **V1.1.3 release tag** — Consolidated V1.1 stable release with all cross-platform CI fixes
- **Platform-aware permission validation** — Windows ACL validation via `icacls` for hotspot profiles, token files, and vault keys; Unix `st_mode`/`st_uid` checks preserved on macOS/Linux

### Changed
- `clients/hotspot.py`: `os.O_NOFOLLOW`/`os.O_NONBLOCK`/`os.getuid` guarded for Windows; `_validate_windows_private()` added using `icacls` ACL inspection
- `clients/mcp_server.py`: Token file permission check made platform-aware with Windows ACL validation
- `clients/snapshot.py`: Vault key permission check made platform-aware with Windows ACL validation
- `clients/repo_sync.py`: `NamedTemporaryFile` closed before `os.replace()` to fix Windows `PermissionError` (WinError 32)
- `firmware/components/storage/record_store.c`: `mkdir_p()` ignores `mkdir()` failures to handle Windows `EACCES` on existing directories
- CI matrix confirmed: Windows Server 2022 + macOS + Ubuntu 24.04, Python 3.11 and 3.12 — all 7 jobs pass

### Preserved
- Genesis tag `v0.1.0-alpha` preserved untouched
- V1.0.0 release preserved
- V1.1.0 release preserved
- V1.1.1 release preserved
- V1.0/V1.1 firmware binaries reused unchanged (host-side changes only)

## [v1.1.1] — 2026-12-13 — Universal Cross-Platform Compatibility

### Added
- **Native Windows 10/11 support** — Cross-platform serial transport via `serial.tools.list_ports` (COM ports including COM10-COM256)
- **Cross-platform process locking** — `portalocker` replaces `fcntl.flock` for Windows, macOS, and Linux
- **Cross-platform credential storage** — Windows user-scoped ACLs; Unix 0o600 file permissions
- **Cross-platform Python executable** — `sys.executable` on all platforms; `py` fallback on Windows
- **Cross-platform serial device detection** — VID/PID matching and name-based detection (COM ports, usbmodem, ttyUSB, ttyACM)
- **Cross-platform CI matrix** — GitHub Actions with Windows Server 2022, macOS 13, Ubuntu 24.04; Python 3.11 and 3.12
- **Python 3.14 cryptography issue** — Documented and investigated in CI; recommends Python 3.11/3.12
- **Project memory portability** — Repository-based project identity works across Windows and macOS paths
- **Hook commands** — `python` instead of `python3` in hooks.json for Windows compatibility

### Changed
- Serial device detection: Replaced hardcoded `/dev/` glob patterns with `serial.tools.list_ports.comports()`
- Interprocess locking: Replaced `fcntl.flock` (Unix-only) with `portalocker` (cross-platform)
- Python executable: Changed `python3` to cross-platform `PYTHON_EXE` in MCP configuration
- File permissions: `chmod 0o600` with graceful fallback on Windows
- Agent hook paths: Cross-platform path handling via `pathlib`
- ADAPTER_VERSION bumped to 1.1.1 in setup.py and clients/setup.py

### Preserved
- Genesis tag `v0.1.0-alpha` preserved untouched
- V1.0.0 release preserved
- V1.1.0 release preserved
- V1.0/V1.1 firmware binaries reused unchanged (host-side changes only)

## [v1.1.0] — 2026-12-13 — Universal Auto Memory

### Added
- **Universal AI Memory architecture** — Provider-independent memory appliance: connected AI assistant provides reasoning/summarization; ESP Brain provides persistent storage, retrieval, authorization, provenance, versioning and recovery
- **Cross-session continuity** — Physical demonstration: Session A saves checkpoint → Session B independently authenticates → retrieves context → continues task → saves updated checkpoint
- **Provider independence verified** — NIM phase=0 (0 attempts/requests), no background transmit, all memory ops work without inference credentials
- **Physical stability testing** — Bounded run 3/3 cycles all OK; full 24-hour test in progress
- **Security audit complete** — ERR 400/401/403/429 error propagation; TLSv1.2 minimum; AES-GCM + Scrypt backup; project isolation; client revocation; input validation; no secret exposure

### Changed
- Release version updated from v0.1.0-alpha to v1.0.0 release candidate
- Genesis tag `v0.1.0-alpha` preserved untouched

### Not Verified (Blockers)
- Physical encrypted restoration — no second USB drive available
- Off-network VPN access — no gateway; WireGuard stub only
- Power consumption measurements — no measurement equipment
- Full 24-hour stability test — bounded run passed, full run pending

## [v0.1.0-alpha] — 2026-12-10 — Genesis

### Added
- **First public experimental release** of ESP Brain v0.1.0-alpha (Genesis)
- **Physical 1,000-record intake benchmark** (run ID `5718513e`)
  - 1,000 unique synthetic records persisted to FAT32 USB storage
  - 1,325 total indexed entries (1,000 inbox + wiki + checkpoints + cache)
  - Zero reboots during intake after RTS/DTR fix
- **Four retrieval modes** (all within 10s device deadline):
  - **Keyword:** 5.75s (cold), 0.84s verify
  - **Hybrid:** 9.80s (cold), 1.86s verify
  - **Vector:** 8.64s (cold), 1.86s verify
  - **Exact-source:** 1.89s (cold), 0.07s verify
- **Cold/warm cache parity** — identical on-device performance
- **Retrieval quality metrics:** Top-1 1.0, Recall@6 1.0, MRR 1.0 for all modes
- **Security controls:**
  - Project isolation (ERR 403 for cross-project access)
  - Client revocation (ERR 401 after revocation)
- **Persistence & recovery:**
  - 1,325 indexed records after controlled reboot
  - Zero rejected records during backfill rebuild
  - Index consistency verified across reboots

### Changed
- **Keyword hit-limit optimization:** Reduced index candidate limit from 12 to 6 for keyword mode
  - On-device latency: 8.3s → 5.75s
  - Verify time: 1.9s → 0.84s
- **RTS/DTR hardware reset fix** in `tests/hardware/usb_persistence.py::reset()`
  - Removed RTS toggle that triggered EN pin reset on ESP32-S3
- **Reset reason logging** at startup in `firmware/main/main.c`
  - Logs ESP reset reason (POWERON, PANIC, WDT, BROWNOUT, etc.)
- **Host timeout increased** from 15s to 25s in benchmark harness
  - Accounts for serial transmission overhead (~15s overhead vs 10s device deadline)
- **Retrieval-only benchmark mode** (`--retrieval-only` flag)
  - Skips intake verification for existing records
  - Maintains persistent serial connection
  - Avoids RTS/DTR transitions

### Fixed
- **RTS/DTR hardware reset on serial port open/close** — Root cause of device instability during benchmark
  - pyserial default RTS/DTR behavior toggles EN pin on ESP32-S3
  - Fixed in `tests/hardware/usb_persistence.py::reset()`
- **Trailing whitespace** in `firmware/main/main.c` (git diff --check clean)

### Security
- **RTS/DTR hardware reset behavior** documented and fixed in test helper
- No API keys, Wi-Fi credentials, or authentication tokens in tracked files
- No private memory records or personal data in tracked files
- No machine-specific absolute paths in tracked files

### Known Limitations (Experimental Alpha)
- **Host serial latency:** ~15s host overhead vs 10s device deadline (device meets deadline internally)
- **Serial port open/close triggers hardware reset:** pyserial RTS/DTR default; test helper fixed
- **Cold-cache eject/reboot timeout:** Device remount >45s budget; incomplete cold-cache benchmark
- **Hybrid retrieval margin:** 9.80s leaves 0.2s headroom against 10s deadline
- **Not production-secure:** Alpha for synthetic test data only

### Not Verified (Future Gates)
- 10,000-record physical scalability
- Physical encrypted backup/restore on independent media
- Real NVIDIA NIM outage/recovery
- 24-hour stability testing
- Production VPN access (WireGuard stub only)
- Complete sealed-vault/wiki discovery coverage
- Cross-agent memory transfer via ESP Brain

## [Unreleased]

### Planned for v0.2.0
- Cold-cache eject/reboot optimization
- Hybrid retrieval deadline margin improvement
- 10,000-record physical scalability testing
- Complete sealed-vault/wiki discovery coverage
- Physical encrypted backup/restore validation

---

## Release Notes Template

### Version Format
`v<MAJOR>.<MINOR>.<PATCH>-<STAGE>`

Stages: `alpha`, `beta`, `rc`, `stable`

### Release Checklist
- [ ] Clean firmware rebuild
- [ ] SHA-256 checksums generated
- [ ] Regression suite passed
- [ ] Security audit passed
- [ ] Documentation updated
- [ ] Git tag created
- [ ] GitHub release published (pre-release for alpha/beta)
- [ ] Firmware artifacts uploaded
- [ ] Checksums published
- [ ] Documentation links verified

---

## Version History

| Version | Date | Stage | Notes |
|---------|------|-------|-------|
| v0.1.0-alpha | 2026-12-10 | alpha | Genesis — First public experimental release |