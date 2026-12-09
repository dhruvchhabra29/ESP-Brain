# ESP Brain

ESP Brain is an autonomous, provider-independent personal AI memory and knowledge appliance for ESP32-S3. It combines removable FAT32 storage, deterministic on-device processing, and optional external inference through NVIDIA NIM.

**Release:** v0.1.0-alpha (Genesis) — Experimental Alpha  
**Status:** ✅ Experimental Alpha — For developers and synthetic test data only  
**⚠️ Not production-ready. Not for sensitive personal information.**

---

## Architecture

- **Persistent memory:** BrainFS stores source reports, metadata, revisions, checkpoints and jobs on FAT32 USB storage. The normal mounted vault is plaintext. An opt-in authenticated encrypted vault and encrypted host snapshots are available, with physical recovery acceptance still open.
- **On-device processing:** bounded keyword and optional trigram retrieval, scoped access, context compilation, checkpoints, integrity checks and job state work without an AI provider.
- **Optional semantic processing:** BrainKeeper stages proposals from a configurable OpenAI-compatible provider. NVIDIA NIM and Nemotron are the initial provider. Live inference requires owner-configured Wi-Fi and credentials. Proposals require review.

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

Review the release evidence and security policy before storing private material.

## Verified Features (v0.1.0-alpha)

| Feature | Status | Evidence |
|---------|--------|----------|
| 1,000-record physical intake | ✅ | Run ID `5718513e`, 1,000 unique records |
| Keyword retrieval | ✅ | 5.75s device, 0.84s verify |
| Hybrid retrieval | ✅ | 9.80s device, 1.86s verify |
| Vector retrieval | ✅ | 8.64s device, 1.86s verify |
| Exact-source retrieval | ✅ | 1.89s device, 0.07s verify |
| Cold/warm cache parity | ✅ | Identical on-device performance |
| Project isolation | ✅ | ERR 403 cross-project |
| Client revocation | ✅ | ERR 401 after revocation |
| Persistence after reboot | ✅ | 1,325 indexed, 0 rejected |
| Regression tests | ✅ | 26 Python + inference + C host |

## Known Limitations (Experimental Alpha)

| Limitation | Status |
|------------|--------|
| Host serial latency (~15s overhead) | Documented |
| Serial port open/close triggers hardware reset | Workaround in test helper |
| Cold-cache eject/reboot timeout (>45s) | Documented |
| Hybrid retrieval margin (0.2s) | Documented |
| Not production-secure | Explicit |

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).

## Inspiration

Inspired by **Pi Brain** and the **LLM Wiki architecture** (Andrej Karpathy).

## Links

- **Repository:** https://github.com/dhruvchhabra29/ESP-Brain
- **Release:** https://github.com/dhruvchhabra29/ESP-Brain/releases/tag/v0.1.0-alpha
- **Issues:** https://github.com/dhruvchhabra29/ESP-Brain/issues
- **Documentation:** [RELEASE_REPORT.md](RELEASE_REPORT.md) | [FLASH_INSTRUCTIONS.md](FLASH_INSTRUCTIONS.md)