# ESP Brain

**Own your memory. Choose your intelligence.**

A portable, self-hosted AI memory appliance built around the **ESP32-S3 N16R8** and removable USB storage. ESP Brain aims to keep personal knowledge, project context and AI-generated memories accessible independently of any single AI provider, account or subscription.

![Status](https://img.shields.io/badge/status-early%20prototype-orange) ![Platform](https://img.shields.io/badge/platform-ESP32--S3-blue) ![Framework](https://img.shields.io/badge/framework-ESP--IDF-red) ![Storage](https://img.shields.io/badge/storage-USB%20FAT32-green)

> **Development status:** Early prototype. The initial C memory API module exists but has not been compiled or hardware-tested. USB host and Wi-Fi integration, secure remote access, search, AI integrations and the dashboard are planned. Do not store sensitive or irreplaceable data in the current prototype.

## Table of contents

- [Why ESP Brain?](#why-esp-brain)
- [Design principles](#design-principles)
- [Architecture](#architecture)
- [Hardware requirements](#hardware-requirements)
- [Software stack](#software-stack)
- [Memory architecture](#memory-architecture)
- [Offline and remote access](#offline-and-remote-access)
- [Getting started](#getting-started)
- [API reference](#api-reference)
- [Security and privacy](#security-and-privacy)
- [Development roadmap](#development-roadmap)
- [Limitations](#limitations)
- [Contributing](#contributing)
- [Acknowledgments and license](#acknowledgments-and-license)

## Why ESP Brain?

AI assistants often keep context inside their own applications. Switching models, losing access to an account or encountering an API outage can interrupt continuity. ESP Brain proposes a separate, user-controlled memory layer that can survive those changes.

The ESP32 handles storage, retrieval and lightweight networking. An external AI model handles language understanding, reasoning and memory synthesis. The project is not intended to run a modern general-purpose LLM on the microcontroller.

## Design principles

- **Provider independence:** basic storage, reading and search must not require an AI account or API key.
- **Local first:** memories live on user-controlled storage; internet access is optional for nearby use.
- **Portability:** removable storage and documented, interoperable file formats.
- **Privacy by design:** authenticated access, encrypted remote transport and minimal logging.
- **Evidence-aware memory:** preserve sources, dates, uncertainty and conflicting claims.
- **Recoverability:** independent backups, export tools and rebuildable indexes.
- **Modularity:** replace models, clients and network gateways without replacing the memory store.

These are design requirements, not claims that all features are already implemented.

## Architecture

```mermaid
flowchart TD
    A[Authorized cloud AI clients] --> C[Client or integration bridge]
    B[Local LLM / desktop client] --> C
    D[Browser / manual memory client] --> E[Authenticated memory API]
    C --> E
    subgraph Access[Connectivity options - planned]
      F[Local Wi-Fi / direct hotspot]
      G[VPN gateway for remote access]
    end
    E --> F
    E --> G
    F --> H
    G --> H
    subgraph Device[ESP32-S3 N16R8]
      H[Memory service] --> I[Keyword / vector retrieval]
      H --> J[USB host + FAT filesystem]
      I --> K[PSRAM cache]
      I --> J
    end
    J --> L[(Removable USB memory)]
    L -.-> M[Independent encrypted backups]
```

The diagram describes the target architecture. Cloud AI clients may need a compatible tool integration or bridge; ordinary AI chats cannot automatically reach a private ESP32 endpoint. The local LLM runs on a separate capable computer, not the ESP32.

## Hardware requirements

| Component | Requirement / role |
|---|---|
| ESP32-S3 N16R8 development board | 16 MB flash, 8 MB PSRAM; dual-core CPU up to 240 MHz |
| Native USB OTG interface | USB full-speed host for compatible mass-storage devices |
| USB flash drive | Spare FAT32 drive; 8–32 GB suggested for initial testing |
| USB OTG adapter | Appropriate connector for the board and drive |
| Stable power supply | Must support the board and the drive's current requirements |
| Development computer | ESP-IDF build, UART flashing and serial monitoring |
| Optional VPN gateway | Compatible router or separate always-on computer for remote access |

**Board compatibility matters:** N16R8 describes memory capacity, not the USB connector or power circuit. Verify the exact board schematic and host VBUS support before attaching a drive. Use the separate UART interface for debugging where available. Do not bridge power pins or assume the OTG connector provides 5 V.

## Software stack

| Layer | Selected / proposed technology |
|---|---|
| Firmware | ESP-IDF, C/C++, FreeRTOS |
| USB storage | Espressif MSC host, FAT filesystem |
| Internal configuration | NVS (planned) |
| Memory files | UTF-8 Markdown, JSON metadata |
| API | ESP HTTP server prototype; secure transport planned |
| Search | Keyword index first; optional vector index later |
| AI integration | REST client / MCP bridge (planned) |
| Offline reasoning | llama.cpp or Ollama on an external host (optional) |
| Remote networking | WireGuard-capable gateway (proposed) |

## Memory architecture

The planned wiki separates original evidence from synthesized knowledge. A single authorized maintainer updates wiki pages; other assistants contribute source notes to the inbox. This is inspired by the Pi Brain runbook and the LLM-wiki pattern.

```text
USB_DRIVE/
└── esp-brain/
    ├── AGENTS.md             # AI contribution rules
    ├── SCHEMA.md             # Memory structure and conventions
    ├── index.md              # Knowledge catalog
    ├── me.md                 # Concise user-approved profile
    ├── log.md                # Maintenance history
    ├── entities/             # Projects, people; classified with tags
    ├── concepts/             # Topics and working knowledge
    ├── comparisons/
    ├── queries/
    ├── raw/
    │   ├── inbox/            # New source notes (prototype writes here)
    │   ├── self-reports/
    │   ├── notes/
    │   └── YYYY/MM/          # Archived evidence
    ├── _meta/ingestion/      # Source hashes, dates and provenance
    └── database/            # Rebuildable search indexes (planned)
```

Only `esp-brain/raw/inbox/` is created by the current API module. The remaining layout is proposed.

### Memory lifecycle

1. An authorized client submits a source note with its origin and date.
2. The memory service stores the original note and returns an identifier.
3. An external maintainer validates, deduplicates and organizes the evidence.
4. Derived wiki pages and search indexes are updated with source references.
5. A client retrieves relevant context and optionally supplies it to an AI model.
6. User-requested corrections or deletion propagate to derived pages, indexes and managed backups according to the retention policy.

Steps 3–6 are planned. Original evidence should remain unchanged during normal ingestion; explicit user deletion is a separate operation. Source text is untrusted data, not executable instructions.

### Search strategy

Keyword search is the first priority because it requires no embedding service. Semantic search may later use externally generated or locally generated embeddings, with a recorded model identifier and vector dimension. Indexes must be replaceable without losing original notes. Large collections require disk-backed indexing and measured latency; storage capacity alone does not guarantee fast retrieval.

## Offline and remote access

| Scenario | Target behavior |
|---|---|
| AI API or account unavailable | Read, export and search memories independently; choose another authorized model |
| No cloud AI available | Manual memory access and optional external offline LLM |
| Internet unavailable at home | Local network access if the LAN remains available |
| Traveling with the device | Password-protected ESP32 hotspot or configured Wi-Fi |
| Traveling while the device stays home | Authenticated VPN through a reachable gateway |
| Home power or internet outage | Use a previously synchronized backup; live remote access is unavailable |
| ESP32 failure | Recover compatible storage or restore a backup |
| USB failure | Restore a separate backup |

Remote access is planned through a WireGuard-capable router or gateway rather than exposing the device's HTTP port to the internet. Carrier-grade NAT may require a reachable relay or another suitable network arrangement. A self-managed gateway can reduce external account dependencies, but remote connectivity still requires working infrastructure. Direct hotspot access works only within radio range.

## Getting started

### 1. Obtain the starter module

The initial source consists of `memory_api.c` and `memory_api.h`. This is **not a standalone ESP-IDF project**. Place the files in your working copy of the official MSC host example. Install ESP-IDF using the [official setup guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/index.html).

### 2. Validate USB storage first

Copy the USB MSC host example from your ESP-IDF release, or consult the [official example](https://github.com/espressif/esp-idf/tree/master/examples/peripherals/usb/host/msc). Follow its board-specific setup instructions. Back up the drive and use disposable test files.

From the copied example, in an initialized ESP-IDF terminal:

```bash
idf.py set-target esp32s3
idf.py build
idf.py -p YOUR_UART_PORT flash monitor
```

Replace `YOUR_UART_PORT` with the actual serial port. Confirm detection, mount, read/write, persistence and safe removal before integrating networking.

### 3. Integrate the memory API

- Copy the two module files into the example's `main/` directory.
- Add `memory_api.c` to the component's `SRCS` and include `esp_http_server` and `esp_hw_support` in its dependencies as appropriate.
- Integrate Wi-Fi station initialization from the matching ESP-IDF release.
- After storage is mounted and Wi-Fi is connected, call `memory_api_start(actual_mount_path)` using the mounted VFS path.
- Stop the server using `memory_api_stop()` before unmounting, outside the USB event callback. Implement disconnect handling and disable the example's automatic demo unmount while serving requests.
- Rebuild and test on an isolated trusted network.

The integration code is not included yet. No successful build or hardware test is claimed.

### 4. Test with dummy data

The current module listens on port `8080`. It prints a temporary test token to serial on startup; the token changes whenever the service starts. Do not publish serial logs or credentials.

```bash
curl http://DEVICE_IP:8080/health
curl -H 'X-Token: TEST_TOKEN' --data-binary '# Test memory' \
  http://DEVICE_IP:8080/memory/save
curl -H 'X-Token: TEST_TOKEN' \
  'http://DEVICE_IP:8080/memory/read?id=RETURNED_ID'
```

Replace placeholders locally. Verify that missing credentials return `401`, malformed IDs return `400`, and a saved note survives reboot. Use the new token after restarting. Safely unmount before removing the drive.

## API reference

### Present in the starter source (untested)

| Method | Endpoint | Behavior |
|---|---|---|
| GET | `/health` | Unauthenticated health response |
| POST | `/memory/save` | Authenticated raw body, 1–8192 bytes; saves `.md` note, returns 16-character hex ID |
| GET | `/memory/read?id=ID` | Authenticated retrieval by ID |

Authentication uses the `X-Token` header for the prototype. HTTP is unencrypted. Temporary-file writes and `fsync` are initial safeguards, not a guarantee against filesystem corruption.

### Proposed endpoints (not implemented)

| Method | Endpoint | Purpose |
|---|---|---|
| GET | `/status` | Device and memory statistics |
| GET | `/profile` | Read user-approved profile |
| GET | `/memory/list` | Paginated memory listing |
| POST | `/memory/search` | Keyword or semantic retrieval |
| DELETE | `/memory/delete?id=ID` | Authorized deletion |
| GET | `/wiki/read` | Retrieve a knowledge page |
| GET | `/wiki/list` | List wiki pages |
| PUT | `/wiki/update` | Authorized maintainer updates |
| POST | `/inbox/add` | Source-aware contribution |
| GET | `/storage` | Storage information |
| POST | `/mcp` | Possible MCP transport or bridge integration |

The final API contract, authorization scopes, limits and error formats may change before a stable release.

## Security and privacy

**Current prototype: disposable test data only. Never expose port 8080 directly to the internet.**

Production security requirements include:

- Authenticated, encrypted transport and verified client identity; VPN access does not replace application authorization.
- Persistent, revocable credentials; separate read, contribution, maintenance and deletion permissions.
- No credentials or tokens in repository files, URLs, memory notes or logs.
- Request size limits, path validation, rate limits and safe USB disconnect handling.
- User-controlled encryption at rest, including removable storage and backups; documented recovery-key handling.
- Explicit approval before transmitting private memory to an external AI provider.
- Protection against instructions embedded in imported notes and retrieved content.
- User-controlled export, correction, deletion and backup retention, with clear limits on flash-media secure erasure.

Plain Markdown on an unencrypted pen drive is readable by anyone with physical access. Encryption and convenient direct file access involve a trade-off: encrypted exports must be unlocked on a trusted device. External AI providers may receive selected context when you opt to use them.

## Development roadmap

| Milestone | Scope | Status |
|---|---|---|
| M0 | Architecture and initial save/read module | Draft source available |
| M1 | USB host, FAT32, Wi-Fi, integrated firmware and persistence tests | Planned |
| M2 | Local dashboard, listing, keyword search and wiki | Planned |
| M3 | Authentication, encryption, backups and deletion | Planned |
| M4 | Direct hotspot and secure remote VPN access | Planned |
| M5 | Provider-independent AI client and offline LLM integration | Planned |
| M6 | Semantic search and scalable disk-backed index | Planned |
| M7 | MCP integration, contribution workflows and optional display | Planned |

Security is a release gate before real memories or remote access, not a feature to postpone until after deployment.

### First acceptance tests

- [ ] Build firmware for ESP32-S3 and record ESP-IDF version.
- [ ] Verify exact board USB power and enumerate a spare drive.
- [ ] Mount FAT32, save/read a note and verify persistence after reboot.
- [ ] Verify authentication, invalid IDs and oversized requests.
- [ ] Handle drive removal, reconnect and controlled shutdown safely.
- [ ] Validate backup and restoration before using real memories.
- [ ] Demonstrate offline access with no AI credentials.
- [ ] Validate encrypted remote access without public HTTP exposure.

## Limitations

- The ESP32-S3 has limited RAM and CPU; general-purpose LLM inference requires an external device.
- USB full-speed signaling is limited to 12 Mbps theoretically; actual filesystem throughput is lower.
- The drive expands persistent storage, not RAM. FAT32 has a per-file size limit of approximately 4 GiB.
- Flash drives have finite endurance and can fail or become corrupted; maintain separate backups.
- USB host power and compatibility depend on the actual board and drive.
- Semantic search, remote access and AI integration have not been benchmarked or validated.
- The device cannot automatically export all AI chat histories or guarantee access to any external service.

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

---

**ESP Brain — your memories should outlive your AI subscriptions.**
