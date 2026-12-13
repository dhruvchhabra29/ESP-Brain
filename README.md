# ESP Brain

ESP Brain is an autonomous, provider-independent personal AI memory and knowledge appliance for ESP32-S3. It combines removable FAT32 storage, deterministic on-device processing, and optional external inference through NVIDIA NIM. **No inference provider is required for V1.0.**

**Release:** v1.0.0 — Release Candidate
**Status:** NO-GO for stable publication — all software gates verified, 24-hour stability test pending
**⚠️ Experimental release. Physical encrypted restoration, off-network VPN access, and power measurements remain unverified.**

---

## Architecture

- **Persistent memory:** BrainFS stores source reports, metadata, revisions, checkpoints and jobs on FAT32 USB storage. The normal mounted vault is plaintext. An opt-in authenticated encrypted vault and encrypted host snapshots are available, with physical recovery acceptance still open.
- **On-device processing:** bounded keyword and optional trigram retrieval, scoped access, context compilation, checkpoints, integrity checks and job state work without an AI provider.
- **Optional semantic processing:** BrainKeeper stages proposals from external AI assistants or a configurable OpenAI-compatible provider. NVIDIA NIM and Nemotron are an initial optional provider. Live inference requires owner-configured Wi-Fi and credentials. Proposals require review. **ESP Brain never requires an inference response to complete ordinary storage, retrieval or recovery operations.**

## Hardware

The tested board family is **ESP32-S3 N16R8** with 16 MB flash and 8 MB PSRAM. USB-host use needs supported board power and wiring plus a USB drive. Check the exact board revision and VBUS capacity before deployment. A computer is needed to build and flash firmware, or an already provisioned board can be accessed through its authorized hotspot.

## Build and Test

Install ESP-IDF v5.5.6 for `esp32s3`, then from the repository root run:

```sh
. /path/to/esp-idf/export.sh
idf.py -C firmware set-target esp32s3
idf.py -C firmware build
sh tests/host/run.sh
sh tests/host/run_inference.sh "$IDF_PATH"
python3 -m pip install -r clients/requirements.txt
python3 -m unittest discover -s tests/host -p 'test_*.py'
```

Flash with `idf.py -C firmware -p PORT flash` after selecting the correct serial port. The firmware reports storage status over UART. Never use a production drive for bench tests.

## Authorized Client Access

Python REST, report import, backup and read-only MCP utilities are documented in [clients/README.md](clients/README.md). A client needs a provisioned device profile, trusted certificate and scoped credential. No supported integration reads complete commercial assistant histories automatically. Use supported exports or reviewed reports.

`brain.py` is a legacy UART bench helper. Install `pyserial` and set `ESP_BRAIN_PORT` to the ESP32 serial device when multiple serial devices are present. Its quick-save path is a development interface, not the scoped REST client.

## Privacy and Limits

The removable FAT32 vault is plaintext unless the explicit sealed-vault workflow is used. Host snapshots use a separate passphrase and recovery key. Keep keys outside the repository and maintain an independent recovery copy. The direct hotspot serves local access. Private off-network access needs a separately configured and verified gateway. The repository's WireGuard code is currently a stub and does not provide a working VPN tunnel. No public port forwarding is configured by default.

**ESP Brain does not promise:**
- Automatic capture of every agent conversation
- Permanent memory
- Exact token savings
- A functioning VPN
- Production security
- Physical encrypted restoration (unverified — no second USB drive available)
- Off-network VPN access (unverified — no gateway available)
- Power consumption measurements (unverified — no measurement equipment available)

Review the release evidence and security policy before storing private material.

## Verified Features (v1.0.0 Release Candidate)

| Feature | Status | Evidence |
|---------|--------|----------|
| Storage reliability (recovery after reboot) | ✅ Physical | Controlled reboot: 5/5 records persist, 0 ENFILE errors |
| Keyword retrieval | ✅ Physical | median 8010ms, worst 8076ms (within 10s deadline) |
| Hybrid retrieval | ✅ Physical | median 8054ms, worst 8058ms |
| Vector retrieval | ✅ Physical | median 8034ms, worst 8066ms |
| Project isolation | ✅ Physical | ERR 403 cross-project denial |
| Client revocation | ✅ Physical | ERR 401 after revocation |
| Regression tests | ✅ Host | C host (9 groups + 6 tests), C inference, Python 26/26 |
| Provider independence | ✅ Verified | NIM phase=0, 0 attempts/requests, no auto-transmission |
| Cross-session continuity | ✅ Physical | Session A → checkpoint → Session B → retrieve → continue → verify |
| Exact-source retrieval (`client-context @<id>`) | ✅ Physical | `client-grant` digest fix applied (guard_digest matches `client-context`/`client-read`/`client-find`); authorized exact-source returns record, wrong topic/unknown ID/bad token rejected; revoked client denied |
| 24-hour stability testing | NO-GO pending | Bounded run 3/3 cycles OK; full 24-hour run not yet executed on final firmware; macOS UART harness read issue prevents automated full run |

## Known Limitations

| Limitation | Status |
|------------|--------|
| Host serial latency | ~15s overhead vs 10s device deadline; device meets internally |
| Serial port open/close reset | Workaround in test helper |
| Hybrid retrieval margin | ~8s worst case; minimal ~2s margin against 10s deadline |
| Physical full-vault test | Limited by UART throughput (~8s/record); 1000-record test infeasible via UART |
| macOS UART harness read issue | `session13_stability.py` drain() cannot reliably read all UART bytes on macOS — full stability run requires manual intervention or a different host |
| Physical encrypted restore | Unverified — no second USB drive |
| Off-network VPN access | Unverified — no gateway; WireGuard stub only |
| Power consumption | Unverified — no measurement equipment |
| Not production-secure | Explicit — experimental release |

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).

## Inspiration

Inspired by **Pi Brain** and the **LLM Wiki architecture** (Andrej Karpathy).

## Links

- **Repository:** https://github.com/dhruvchhabra29/ESP-Brain
- **Release:** https://github.com/dhruvchhabra29/ESP-Brain/releases/tag/v0.1.0-alpha
- **Issues:** https://github.com/dhruvchhabra29/ESP-Brain/issues
- **Documentation:** [RELEASE_REPORT.md](RELEASE_REPORT.md) | [FLASH_INSTRUCTIONS.md](FLASH_INSTRUCTIONS.md)