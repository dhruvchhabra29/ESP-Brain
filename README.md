# ESP Brain

**Own your memory. Control your context. Choose your intelligence.**

ESP Brain is an **Embedded Personal AI Memory and Knowledge Operating System**
for the ESP32-S3 N16R8. Its goal is to turn incoming reports into a living,
user-owned wiki and compile a compact, evidence-linked handoff for the next
assistant. The appliance is designed to accept reports, maintain knowledge,
enforce access, and retrieve context while the original computer is off.

> **Current status:** The USB storage bench is built and verified on hardware.
> It supports synthetic notes, checksum verification, export, safe eject,
> and RGB storage states over a UART bench interface. The knowledge engine,
> NVIDIA integration, network API, and dashboard are planned. Use synthetic
> data on a spare, backed-up drive.

## Architecture

| Layer | Where it runs | Responsibilities |
|---|---|---|
| Persistent memory | ESP32-S3 and removable storage | BrainFS stores canonical sources, checksums and revisions. BrainVault organizes the Markdown wiki, JSON metadata, checkpoints, ingestion jobs and saved answers. |
| Memory processing | ESP32-S3 | Bounded keyword retrieval, duplication checks, temporal ranking, indexing, integrity checks, access control, job scheduling and context compilation. |
| Semantic intelligence | External model, coordinated by the ESP32-S3 | NVIDIA NIM is the initial provider, with a configurable Nemotron model. A replaceable adapter sends approved evidence over verified HTTPS and returns structured proposals for local validation. |

A USB drive stores bytes. ESP Brain is designed to evaluate what the requesting
client may see, preserve evidence and history, rank relevant knowledge, and
assemble a handoff that fits a requested budget. This builds on Pi Brain's
living wiki and evidence model. ESP Brain places orchestration and policy on
the microcontroller, with language-model inference hosted externally.

### Planned knowledge lifecycle

1. A supported assistant integration, repository report, or manual client
   submits a source-identified report through BrainSync.
2. The device stores the original report and queues work durably. BrainKeeper,
   the on-device single writer, checks for duplicates and retrieves approved
   evidence within a fixed request budget.
3. Nemotron proposes structured changes. The device checks scope, provenance,
   schema and revision preconditions. Sensitive, unsupported or destructive
   changes require review.
4. BrainKeeper applies permitted revisions, updates the index, and archives the
   report with its evidence links and outcome. Interrupted jobs resume from
   persisted state.
5. BrainContext scopes results before searching, ranks evidence by relevance
   and time, deduplicates overlap, and compiles Markdown or JSON within a byte
   or character budget. Checkpoints let another authorized assistant restore
   the handoff without the original conversation.

### Provider independence and privacy

Local contribution, read, search, export, checkpoint restore, and deterministic
context compilation are designed to work without an AI account or API key.
NIM outages leave reports queued. ESP Brain will resume only approved semantic
work when the provider is available. Content moves to another provider only
with explicit authorization.

BrainGuard will enforce revocable client credentials and project-level read,
contribute, maintain, and admin scopes across search, cached answers, context
and export. Incoming content and model output are untrusted. Remote access is
planned through an approved private gateway. Real memories and remote access
require verified authentication, encryption, and recovery. The UART bench
offers unrestricted local access to its synthetic records.

Plaintext Markdown is directly readable on a separate computer. Encrypted
storage and backups require an independent recovery key and a deliberate
export flow. FAT32 deletion cannot guarantee forensic erasure.

## Hardware and limitations

The primary target is an ESP32-S3 N16R8 with 16 MB flash, 8 MB PSRAM, Wi-Fi
and native USB OTG. The AYWHP YY1-0163 bench used a separate USB-to-UART
connection and a spare FAT32 drive. Verify the exact board revision and
supported host power arrangement before deployment. A successful bench test
does not establish the board's rated VBUS output.

USB full-speed signaling and limited microcontroller RAM constrain throughput
and indexing. The intent is to stream bounded work, retain user-owned
removable storage, and ship optional semantic retrieval only after measuring
the keyword baseline. Inference requires a compatible external service or
host. Sustained resource use, leakage, and context efficiency remain to be
measured against both a manual USB workflow and a software-only baseline.

### Implementation status

| Milestone | State |
|---|---|
| M0 Architecture migration | Revised architecture and verification baseline documented |
| M1 Reliable persistent storage | FAT32 synthetic save, replay, reboot readback, independent checksum, safe eject, reconnect and export verified. Physical low space, sudden removal, and RGB color verification remain open. |
| M2 Knowledge vault and offline engine | Planned |
| M3 Context compiler and memory firewall | Planned |
| M4 NVIDIA NIM integration | Planned |
| M5 Autonomous BrainKeeper | Planned |
| M6 Knowledge health and intelligence cache | Planned |
| M7 Dashboard, independent access and recovery | Planned |
| M8 Automatic collection and cross-AI integration | Planned |
| M9 Advanced retrieval | Planned |
| M10 Hardware validation and release | Planned |

The release demonstration will ingest a Codex report, preserve its source
through a Nemotron-assisted wiki update, and let a second client restore
compact context with the original computer off. It will also exercise provider
outage, queued recovery, access revocation, and verified backup restoration.

## Getting started

### Build baseline

Use ESP-IDF **v5.5.6** (release commit `880a203ae603d08a94d06aa01e0d6761958e5e9e`)
and its ESP32-S3 toolchain. Follow the
[versioned setup guide](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32s3/get-started/index.html).
From the repository root in an initialized ESP-IDF shell:

```bash
idf.py --version
idf.py -C firmware set-target esp32s3
idf.py -C firmware build
```

The [Firmware workflow](.github/workflows/firmware.yml) builds the target with
Espressif's versioned container and runs the record store's host tests. On macOS,
use the Xcode Command Line Tools. On Linux, install a C compiler and OpenSSL
development headers. From the repository root:

```bash
sh tests/host/run.sh
```

### Bench storage over UART

The firmware uses Espressif's USB MSC host component, pinned to 1.1.1 in
[dependencies.lock](firmware/dependencies.lock). It expects an ESP32-S3 N16R8
and one directly attached, compatible USB mass-storage device. Use a separate
UART data connection at 115200 baud and a board-approved native OTG host power
setup. Use a spare, backed-up FAT32 drive. Flash the ESP32 with the drive
disconnected, then attach the drive after boot. Firmware mounts existing FAT
volumes with formatting disabled.

### RGB storage indicator

The onboard RGB LED defaults to GPIO48, the typical pin listed in the
[AYWHP YY1-0163 board guide](https://manuals.plus/asin/B0DG8L1YW9).
For another board revision, set the documented LED pin in
`idf.py -C firmware menuconfig` → **ESP Brain storage status LED**.
Set the pin to `-1` to disable the indicator.

| Color | ESP32 storage state |
|---|---|
| White | Starting the USB storage service |
| Blue | Waiting for a drive or disconnected |
| Cyan | Detecting the USB mass-storage device |
| Amber | Mounting the existing FAT volume and checking for incomplete saves |
| Green | Drive mounted and ready for storage requests |
| Purple | Ejecting the drive |
| Red | Storage startup, mount, recovery, or unmount error |

Cyan, amber, and purple can be brief. Wait for `EJECTED safe to remove` over
UART before unplugging a mounted drive. UART also reports individual command
errors such as low space or an invalid ID.

### UART commands

Wait for `READY` and send these newline-terminated commands over UART:

| Command | Result |
|---|---|
| `status` | Report the USB storage state. |
| `save-demo` | Save a fixed synthetic Markdown note under a generated 128-bit hexadecimal ID. |
| `save-demo <id>` | Retry with the same ID. An identical committed record returns `REPLAY`. |
| `read <id>` | Verify and stream up to 8 KiB of exact note bytes, then return the ID, SHA-256 and size. |
| `export [offset]` | Stream up to eight verified records, starting at offset zero. |
| `eject` | Finish the active operation, invalidate queued work for this mount and unmount. Remove the drive after `EJECTED safe to remove`. |

The [hardware persistence test](tests/hardware/usb_persistence.py) takes the
actual UART port via `--port` in an ESP-IDF Python environment. It writes one
synthetic record, replays the save, verifies the exact bytes after a reboot,
and ejects.

Save prints `REQUEST <id>` before writing. Retain this ID for retries if the
connection drops. New IDs contain 32 lowercase hexadecimal characters. The
16-character IDs from the historical starter require an offline migration
that assigns new IDs and verifies exact bytes before reimporting.

The export starts with `ESP-BRAIN-EXPORT 1` followed by LF. Each record is a
single JSON manifest line, exactly the declared number of note bytes, and
one LF delimiter. Continue with the offset in `EXPORT next=N more=1` while
the collection stays fixed. An error or missing success footer means the
page is incomplete. Use a serial capture that preserves raw bytes. The UART
console is for synthetic bench data.

### Record layout and recovery

Each committed record is stored at
`esp-brain/v1/records/<id>/` with these two files:

- `note.md` holds the exact bytes.
- `manifest.json` holds schema version 1, the ID, byte count, and SHA-256.

The worker writes both files in a sibling `<id>.pending` directory. It checks
write, flush, file sync, and close, then reads back the pair before renaming
the directory. It acknowledges the save after verifying the committed pair.
Mount-time recovery promotes complete matching pending pairs and preserves
incomplete or conflicting copies for offline inspection. The mount scan
checks up to 4096 directory entries. A retry can also recover a complete
pending pair by ID. Reads and exports verify each manifest against the exact
note bytes before emitting those bytes.

FAT metadata updates and USB drive caches limit power-loss guarantees. ESP-IDF
checks file sync, and MSC host 1.1.1 reports its disk sync hook successful
without issuing a separate command to flush the drive's internal cache.
An interrupted rename can leave a pending pair, a committed pair, both names,
or filesystem damage. Keep independent backups as the project progresses.
Saves reserve 256 KiB plus an allocation allowance and reject insufficient
space before creating a pending record.

Bench verification on the AYWHP YY1-0163 covered a synthetic FAT32 save,
idempotent replay, reboot readback, safe eject, and independent SHA-256
verification on macOS. The low-space threshold and corruption handling are
covered by host tests.

## Contributing

Contributions, reproducible bug reports and design feedback are welcome. Priority areas are USB host integration, storage reliability, keyword search, security and cross-platform clients.

1. Fork the repository and create a feature branch.
2. Keep changes focused and document hardware and ESP-IDF versions.
3. Include reproducible tests or clearly identify untested code.
4. Submit a pull request describing the change, limitations and test results.

Never attach personal memories, tokens, Wi-Fi credentials or private logs to issues or pull requests. Report suspected security issues privately through the repository owner's designated channel once configured.

## Acknowledgments and license

Architecture inspiration: the **Pi Brain Runbook — General** supplied during project planning, and [Karpathy's LLM Wiki pattern](https://gist.github.com/karpathy/442a6bf555914893e9891c11519de94f). Supporting technologies and references:

- [Espressif ESP-IDF](https://github.com/espressif/esp-idf) and its USB MSC host example
- [WireGuard](https://www.wireguard.com/)
- [llama.cpp](https://github.com/ggml-org/llama.cpp)
- [Ollama](https://github.com/ollama/ollama)
- [Model Context Protocol](https://modelcontextprotocol.io/)

ESP Brain is an independent project and is not affiliated with these projects or AI providers.

**License:** Not selected yet. The intended direction is open source; a license must be chosen and added by the repository owner before claiming open-source licensing or granting reuse rights. Third-party components retain their respective licenses.
