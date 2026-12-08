# ESP Brain

**Own your memory. Control your context. Choose your intelligence.**

ESP Brain is an **Embedded Personal AI Memory and Knowledge Operating System**
for the ESP32-S3 N16R8. Its goal is to turn incoming reports into a living,
user-owned wiki and compile a compact, evidence-linked handoff for the next
assistant. The appliance is designed to accept reports, maintain knowledge,
enforce access, and retrieve context while the original computer is off.

> **Current status:** The ESP32 bench has verified persistent FAT32 records,
> scoped offline context, reviewed knowledge publication with hosted NVIDIA NIM,
> and certificate-verified HTTPS requests on the device's own network stack.
> The repository includes a local dashboard, encrypted snapshot tools, REST
> and MCP clients, and retrieval and release verification harnesses. A separate
> Windows device passed the hotspot context, checkpoint and revocation test.
> The owner verified Windows context and checkpoint restore over the saved
> hotspot while the ESP32 ran from a power bank and the original Mac was off.
> Production storage and recovery remain deployment checks. Use synthetic data
> on a spare drive.

## Share project memory across devices and AI agents

Use one ESP Brain as the shared project memory for your agents. For example,
Codex on a Mac and a local agent on the same Mac can submit separate reports
to `example-project`. Claude Code on Windows can then retrieve the latest
authorized context, and you can open the dashboard on your phone and pass the
context to a chat assistant manually. The ESP32 holds the reports, source
references, and checkpoints, so a handoff can work after the first device
powers off. Keep syncing source code through Git.

1. **Give each agent installation a project-scoped client ID and token.**
   Use `contribute` for agents that only submit reports, `read` for agents that
   only retrieve context, and `read-contribute` for agents that do both or
   create checkpoints. The physical owner can revoke an individual grant
   without interrupting the other agents. The current firmware supports eight
   grants, each scoped to one project. See [client grant setup](#m3-client-access-bench).
2. **Save a report at the end of a work session.** Include what changed,
   decisions, test evidence, unresolved issues, and the next action. Review
   the report before submission. Use the [report template](clients/README.md#reviewed-assistant-reports)
   with the same project and topic across devices. The ESP32 keeps each
   original report with its contributor and evidence. BrainKeeper can turn
   reviewed findings into wiki entries.
3. **Retrieve a handoff at the start of the next session.** Ask the device
   to compile a budgeted context for the project and topic. Save a checkpoint
   when the next agent needs the exact same package. Use the CLI, a [compatible
   read-only MCP client](clients/README.md#mcp), or copy the context from the
   HTTPS dashboard. Commercial chat apps use reports and context you explicitly
   select and share. Their full chat histories stay in their own apps.

Join the ESP Brain hotspot on each computer and save its trusted CA as
`brain-ca.pem`. Prepare `report.local.json` on the Mac using the template.
Save `context-request.json` on Windows with the same project and topic, for
example `{"project":"example-project","topic":"storage","budget":2048,"json":false}`.
Run each command from the repository root on the indicated computer. The CLI
prompts privately for that client's token. Pass the context output to the
receiving agent along with its next task.

```sh
# Mac, using a read-contribute grant
python3 clients/report.py manual report.local.json > request.local.json
python3 clients/brainlink.py --client mac-codex --trust brain-ca.pem contribute request.local.json

# Windows, using a separate read grant
python3 clients/brainlink.py --client windows-agent --trust brain-ca.pem context context-request.json
```

Direct hotspot access works offline. Cloud agents on those devices need
their own internet connection. Shared Wi-Fi access and automatic semantic
scheduling are still in development. The standalone Windows test verified
context and checkpoint restoration from the ESP32 with the original Mac off.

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
| M2 Knowledge vault and offline engine | Structured inbox, filtered offline search, rebuildable source index, and immutable wiki history |
| M3 Context compiler and memory firewall | Project-scoped access, budgeted context, and offline checkpoint restore |
| M4 NVIDIA NIM integration | Authenticated live Nemotron 3.5 Lightning call verified on ESP32-S3 |
| M5 Autonomous BrainKeeper | Offline queue, reviewed hosted proposal, and one persistent owner-authorized schedule. Re-arm privately after reboot. |
| M6 Knowledge health and intelligence cache | Deterministic paged lint, evidence-date ranking and a scoped revision-bound cache |
| M7 Dashboard, independent access and recovery | Standalone Windows restore verified. Encrypted snapshots and an opt-in sealed vault are available for testing. Physical recovery and private off-network access remain. |
| M8 Automatic collection and cross-AI integration | Scoped REST client, reviewed reports, durable Git cursor and read-only MCP bridge |
| M9 Advanced retrieval | Bounded keyword and character-trigram ranking with an optional quantized ranking mode. |
| M10 Hardware validation and release | Release verification harness and hardware soak. Deployment acceptance remains open. |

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

The custom [partition table](firmware/partitions.csv) reserves a 1500 KiB
factory app and a separate encrypted hotspot configuration partition. The
factory app, default NVS and PHY offsets are unchanged from M3. For an
existing generated `sdkconfig`, select **Custom partition table CSV** under
**Partition Table** in `idf.py -C firmware menuconfig` and use `partitions.csv`.
Enable **mbedTLS certificate expiry check** under **Component config → mbedTLS**.
Flash the bootloader, partition table and app together to upgrade from M3.

The [Firmware workflow](.github/workflows/firmware.yml) builds the target with
Espressif's versioned container and runs both host suites. On macOS, use the
Xcode Command Line Tools. On Linux, install a C compiler and OpenSSL
development headers. From the repository root in the ESP-IDF shell:

```bash
sh tests/host/run.sh
sh tests/host/run_inference.sh "$IDF_PATH"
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
| Blue | No filesystem mounted. UART distinguishes `DISCONNECTED` from `UNMOUNTED`. |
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
| `eject` | Finish the active operation, invalidate queued work, and unmount. Wait for `EJECTED safe to remove`. |
| `mount` | Remount an attached drive after eject. Wait for `MOUNTED` before sending storage commands. |
| `inbox-demo` | Submit a synthetic project report. A second submission returns `INBOX_REPLAY` and the same ID. |
| `inbox-read <id>` | Verify and stream the original inbox source bytes. |
| `inbox-meta <id>` | Verify and stream the inbox provenance JSON. |
| `inbox-find [offset] <word>` | Search verified inbox source bytes offline and return matching IDs and hashes. |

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

### Raw contribution format

Inbox entries live under `esp-brain/v2/raw/inbox/<id>/`. Each directory contains
`note.md` with the original bytes, `provenance.json` with metadata schema 1, and
`manifest.json` with storage schema 2, byte counts, and SHA-256 for both files.
The worker verifies and commits all three together using the pending-directory
journal. The original `v1/records` paths and export format remain readable.

The inbox keys retries by project, contributor, and stable source ID. An
identical report replays. Modified content or metadata under the same key
returns a conflict. Each identifier is at most 48 lowercase ASCII letters,
digits, underscores or hyphens. Titles are UTF-8 up to 120 bytes. The source
limit is 8 KiB. Supplied creation dates use UTC timestamps, evidence dates use
calendar dates, and missing timestamps are represented as JSON null. The bench
marks contributed evidence as reported. The typed save API is currently
exercised by synthetic commands and host fixtures. The
[hardware inbox test](tests/hardware/inbox_remount.py) takes the UART port
via `--port` and reruns the search and software remount sequence while the
spare drive stays connected.

`inbox-find` accepts one ASCII search term of up to 32 characters and performs
case-insensitive substring matching against verified source bytes. Each page
examines up to 32 new directory entries and emits up to eight matches. If the footer
says `more=1`, pass its `next` value as the offset while keeping the collection
unchanged. Existing `export` covers the M1 record collection. Inbox-wide backup export and ranked retrieval belong to later milestones.

### M2 report and wiki workflow

The UART bench accepts one upload at a time. Send a UTF-8 header ending in LF
(or CRLF), wait for `BODY N`, then send exactly `N` source bytes. Wait for the
save receipt before sending the next command. If an upload times out after
`BODY N`, reset the device before issuing more commands so leftover bytes
cannot be interpreted as commands. Use `-` for unknown dates or a root wiki
revision. IDs used as project, topic, contributor, source key and page names
use the lowercase identifier rules above.

| Header or command | Behavior |
|---|---|
| `inbox-add PROJECT TOPIC CONTRIBUTOR SOURCE_KEY CREATED EVIDENCE N TITLE` | Store the original report and schema-2 provenance. The title may contain spaces. |
| `vault-find inbox PROJECT TOPIC OFFSET TERM` | Filter verified inbox records by project and topic. Use `*` for any field or to list without a keyword. |
| `vault-index` | Rebuild the in-memory source-hash index from verified inbox records. |
| `inbox-duplicate ID` | Report another source with the same SHA-256 in the same project, while retaining both provenance records. |
| `wiki-add PROJECT TOPIC PAGE PARENT SOURCE_ID N` | Append a synthetic Markdown revision linked to an inbox source and a parent revision. |
| `wiki-head PROJECT TOPIC PAGE [AFTER]` | Follow up to 32 revisions. Use the returned ID as `AFTER` if `more=1`. |
| `wiki-read ID` and `wiki-meta ID` | Read an exact revision body or its verified provenance. |
| `vault-find wiki PROJECT TOPIC OFFSET TERM` | Search wiki revision history, including earlier revisions. Use `wiki-head` when the current page is needed. |

New wiki pages have immutable revision bundles under
`esp-brain/v2/wiki/revisions/<id>/`. An exact retry replays the same revision.
A competing update from an already-used parent returns `409`. The writer
checks that the source belongs to the same project and to the same topic
when that source specifies one, then preserves the raw source ID and SHA-256.
Bench updates are marked as reported evidence.

The duplicate index holds up to 128 verified source entries and reports
`partial=1` when it cannot cover the collection. A miss on a partial index
returns a storage error so it cannot be mistaken for proof of uniqueness.
The index is disposable and rebuilt after remount or a report mutation.
Keyword retrieval scans the canonical records with a bounded page and remains
available independently of the index. Legacy reports with unknown topics
are included under `*`. Project and topic filters are retrieval controls at
this stage. Per-client access enforcement starts in M3.

To run the [full M2 hardware workflow](tests/hardware/vault_workflow.py), use
the ESP-IDF Python environment and pass the actual UART port via `--port`.
The test uses synthetic reports and wiki pages and leaves the drive ejected
by software.

### M3 client access bench

The physically trusted UART console still provides the M1 and M2 owner
commands. The `client-*` commands exercise the separate client authorization
path. Project metadata is verified and checked before opening a protected
source or wiki body. A record outside the client's project returns the same
lookup response as an absent record.

| Command | Purpose |
|---|---|
| `client-grant CLIENT PROJECT ROLE DIGEST` | Physical-owner command for a single-project grant or credential rotation. |
| `client-revoke CLIENT` | Physical-owner command to remove a grant. |
| `client-read CLIENT TOKEN KIND PROJECT ID` | Read permitted source or wiki bytes. |
| `client-meta CLIENT TOKEN KIND PROJECT ID` | Read permitted record provenance. |
| `client-find CLIENT TOKEN KIND PROJECT TOPIC TERM` | Return up to eight permitted matches from a bounded scan. Use `*` for any topic or to list without a keyword. |
| `client-add CLIENT TOKEN PROJECT TOPIC SOURCE_KEY CREATED EVIDENCE N TITLE` | Use the report body framing above. The authenticated client ID becomes the contributor. |

Use `inbox` or `wiki` as KIND. Roles are `read`, `contribute`,
`read-contribute`, `maintain`, and `admin`. Protected reads require read
permission. Protected report intake requires contribute permission.
A token is 32 cryptographically random bytes encoded as 64 lowercase hex
characters. The grant takes the SHA-256 of that ASCII token. The ESP32 saves
only the digest and scope in internal NVS. Keep the token on the client and
never include it in terminal transcripts, command history, or Git. For bench
testing, the harness generates its synthetic tokens in memory and revokes
the grants before exiting.

A client read or metadata request returns `CLIENT_BODY N`, exactly `N` bytes,
and a success footer. Protected search ends with `CLIENT_FIND_END` and omits
a global directory cursor. This first protected search covers one scan window
of at most 32 entries. Use the [hardware client test](tests/hardware/client_scope.py)
with the actual UART port to verify access and revocation across reboot.
The physical bench remains synthetic-only.

### Offline context and checkpoints

| Command | Behavior |
|---|---|
| `client-context CLIENT TOKEN PROJECT TOPIC TERM FORMAT BUDGET MODE [FROM TO]` | Export a contextual handoff in `json` or `md`, using `current` or `history` mode. |
| `client-checkpoint CLIENT TOKEN PROJECT TOPIC TERM FORMAT BUDGET MODE [FROM TO]` | Persist the exported package and return its checkpoint ID and SHA-256. Requires read and contribute permission plus an exact topic. |
| `client-restore CLIENT TOKEN PROJECT TOPIC ID_OR_LATEST` | Restore the exact package by ID or `latest` for the project and topic. Requires read permission. |

Use `*` for any search term, or for any topic when compiling standalone
context. Optional `FROM TO` dates are inclusive `YYYY-MM-DD` bounds. Use `-`
for an open end. With a date filter, evidence of unknown date is excluded.
Current mode omits wiki revisions with a committed successor. History mode
includes older revisions.

The compiler compares ASCII keyword matches, ranks by occurrence count and
evidence date, and deduplicates by exact source hash. It scans up to four
pages each in the inbox and wiki, includes up to six sources with IDs and hashes,
and emits an explicit marker when the budget omits sources. Output is
normalized ASCII for a common byte and character budget of 256–4096.
Excerpts replace non-ASCII bytes with `?`. Original record bytes stay intact.
The budget counts the package itself and excludes UART framing.

Checkpoints are immutable packages under `esp-brain/v2/checkpoints/`, with
an integrity manifest and project/topic provenance. An identical consecutive
package replays its checkpoint. Each project/topic retains up to 64 revisions.
A full checkpoint history blocks new saves while existing revisions and
`latest` stay readable. The device does not invent a creation timestamp.
Run the [hardware checkpoint test](tests/hardware/context_checkpoint.py)
with the actual UART port on the spare drive. It verifies scoped context,
budgets, restart restoration and revocation without network or AI access.

### M4 synthetic inference bench

The default model is `nvidia/nemotron-3.5-lightning-30b-a3b`, using the NVIDIA-hosted
`https://integrate.api.nvidia.com/v1/chat/completions` endpoint with thinking
disabled and streaming off. The adapter requests JSON in the prompt and
locally validates the completion envelope, token usage and versioned proposal.
It requires one complete choice and source IDs matching the supplied evidence.
Model availability and service quotas depend on the account.
[NVIDIA hosted chat-completions reference](https://docs.api.nvidia.com/nim/reference/nvidia-nemotron-3-5-lightning-30b-a3b-infer)
· [Nemotron model parameters](https://docs.api.nvidia.com/nim/reference/nvidia-nemotron-3-5-lightning-30b-a3b)

Run the [hardware probe](tests/hardware/nim_probe.py) in the ESP-IDF Python
environment over the separate UART connection. The default command runs the
same mock cases as the host suite and checks the live counters stay unchanged.

```bash
python tests/hardware/nim_probe.py --port PORT
```

Add `--live` to explicitly authorize one synthetic attempt. The script
privately prompts for a 2.4 GHz WPA2 network and provider key, and supplies UTC
from the host clock for certificate validation and daily accounting. Enter
credentials only at the local prompts. The firmware keeps provisioning in
RAM, stops Wi-Fi after the attempt and prints only status and resource counts.
The default probe sends a built-in fixture. Use `--model` and `--endpoint`
to select a compatible chat-completions service. TLS verifies the
server with ESP-IDF's bundled CAs and hostname checks. Redirects are disabled.
[ESP-IDF HTTPS client reference](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32s3/api-reference/protocols/esp_http_client.html)

Defaults reserve up to 1,024 input and 384 output tokens per attempt, with five
attempts and 10,000 reserved tokens per UTC day. The input check uses a byte
estimate with a chat-template allowance. The provider supplies actual usage
for accepted replies. JSON payloads are limited to 3 KiB on request and 8 KiB
on response. Wi-Fi association and HTTP operations have separate timeouts.
Internal NVS saves attempts, reserved and reported usage, and retry state.
`nim-status` reports those counters. Transient network failures and rate limits
allow up to three attempts per probe with backoff. An integer `Retry-After`
is respected up to one hour. The owner invokes `--live` again after the printed
`retry_at` UTC epoch to resume a probe. Authentication and certificate failures
pause the probe. Asynchronous HTTP 202 responses end the probe as unsupported.
Local reads, search, context and checkpoint restore work with Wi-Fi off.
BrainKeeper's offline review queue runs independently of the synthetic probe.

### M5 offline BrainKeeper

Each verified inbox record is a durable job. The storage worker scans up to
four directory entries every 15 seconds while the drive is mounted. It stages
one bounded evidence excerpt per unique project, topic and source hash under
`esp-brain/v2/jobs/`. Identical reports keep their original source records.
The worker never publishes a draft until the physical owner approves its
SHA-256. Generated pages use the reserved `keeper-<inbox-id>` namespace.

| Owner UART command | Result |
|---|---|
| `keeper-status ID` | Read the job phase, draft SHA-256 and published revision ID. |
| `keeper-prepare ID` | Prepare a draft immediately or report the current job state. |
| `keeper-review ID` | Return the exact draft bytes using `CLIENT_BODY N` framing. |
| `keeper-approve ID SHA256` | Authorize publication of the reviewed draft bytes. |
| `keeper-apply ID` | Apply an approved draft immediately or replay its receipt. |

The worker writes the source-linked wiki revision first and archives the job
by recording its revision ID. If interrupted between these writes, replay
verifies the same wiki revision before recording the archive receipt. The
raw inbox remains the canonical evidence. The
[hardware workflow](tests/hardware/keeper_workflow.py) exercises approval,
restart and validated model output using an on-device transport fixture.

For an authorized synthetic inbox report, an owner can add `--source ID`
and `--source-hash SHA256` to the private `nim_probe.py --live` command.
The device verifies the bytes before sending them and accepts up to 1,600
bytes, subject to the adapter's input budget. A validated proposal becomes
the pending draft for that report. The owner must review and approve its
new digest. Existing approvals prevent replacement. Job retry and usage
state persists separately from the fixed probe, bound to the selected source,
endpoint and model. One unresolved semantic attempt can be active at a time.
Add `--retry` to `nim_probe.py --live --source ID --source-hash SHA256` to let
that authorized report retry transient failures within a two-minute window.
Use `nim-stop-retries` over UART to stop further automatic attempts. After a
power cycle, reauthorize the same report with private provisioning to resume
its saved backoff.

The [owner scheduling tool](tests/hardware/nim_schedule.py) can save one
authorized synthetic report and its earliest execution time across reboot.
With the drive mounted, queue and arm the same inbox ID, SHA-256, and due UTC
time in Unix seconds:

```sh
python tests/hardware/nim_schedule.py --port PORT queue SOURCE_ID SHA256 DUE_UTC
python tests/hardware/nim_schedule.py --port PORT arm SOURCE_ID SHA256 DUE_UTC
```

The tool checks the uplink before prompting privately for the provider key.
The ESP32 retains credentials in RAM and runs the armed report when due.
After reboot, arm the saved ticket again. Use `status` to inspect it and
`clear` to release the slot after processing. The device still stages a
proposal for owner review. Unattended rearming after boot and automatic
selection of new reports remain release work.

For a complete live bench check, run
`python tests/hardware/nim_live_workflow.py --port PORT` from a private
terminal. Select from the nearby networks found by the ESP32, then enter that
network's password. It checks Wi-Fi before asking for the NIM key, submits one synthetic report,
checks that its exact bytes survive, and displays the proposal for approval.
On approval it verifies the archived revision and original source after
reboot. A failed attempt prints the retained report ID and SHA-256 for retry.
Pass those values to `--resume SOURCE_ID SHA256` after the displayed retry
time. Network diagnostics show connection stages and numeric status without
including credentials or provider response bodies.
Use `--wifi-only` to verify that the ESP32 can join the network and obtain an
IP address without sending a report or using an inference attempt.

The hardware bench received HTTP 200 from hosted Nemotron 3.5 Lightning for
the synthetic report. The device recorded 265 provider-reported tokens and
7.35 seconds for Wi-Fi, inference and local handling. The approved wiki
revision and original report were retrieved by a scoped reader after reboot
with Wi-Fi off. The same request was denied after revocation.

### M6 knowledge health and cache

The owner runs `health inbox|wiki OFFSET [AS_OF [STALE_DAYS]]` for a
bounded integrity check. Use `YYYY-MM-DD` for a trusted reference date or
`-` for unknown. The default threshold is 60 days. Reports include capacity,
corrupt or broken records, job phases and pagination. Staleness does not change
project status. Wiki context uses the date of linked raw evidence.

`cache-add PROJECT REVISION PROVIDER MODEL DATE N` stores up to 4 KiB of framed
Markdown containing the query and synthesized answer. Use `-` for an unknown
generation date. `client-read CLIENT TOKEN cache PROJECT ID` returns the package
only while the client has read access and the cited revision is current and
verifiable. Each cache entry cites one wiki revision and its linked raw source.
The cache remains usable offline. Answers are supplied by the owner in this bench.

### M7 local dashboard and recovery

The dashboard is served directly by the ESP32 over a WPA2 hotspot. It has
no external assets. Start the hotspot on the physical UART with a dedicated
server certificate for `192.168.4.1` and a private key kept outside Git. Use
an EC key to fit the 4096-byte provisioning frame. Use a trusted owner-issued
certificate and verify its hostname or IP. A temporary hotspot stops on reset
or with `--stop`. The regular M4 probe uses the radio exclusively. The
scheduled report and uplink preflight can use an owner-provisioned upstream
Wi-Fi network while the hotspot runs. Both interfaces share the same 2.4 GHz
channel, so hotspot clients may reconnect when the upstream channel changes.
The dashboard accepts requests on the direct hotspot. [ESP-IDF HTTPS server](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32s3/api-reference/protocols/esp_https_server.html)

```bash
python -m pip install -r clients/requirements.txt
python clients/hotspot.py --port PORT --certificate /path/to/device.pem --key /path/to/device.key
```

On the owner Mac or Linux computer, the first start prompts privately for
the WPA2 passphrase and saves an owner-only Wi-Fi profile at
`~/.config/esp-brain/hotspot.json`. The default Wi-Fi name is `ESP Brain`.
Use `--ssid` on the first run to keep an existing network name. Both the
dashboard launcher and the second-device test reuse that name and passphrase.
The owner computer sends the profile over UART at startup. Keep the profile
outside Git and transfer only the generated client bundle to the second device.

For standalone startup, add `--persist` to the launcher command. The ESP32
saves the Wi-Fi name, passphrase and matching HTTPS certificate and key to a
dedicated encrypted NVS partition. It starts the saved hotspot on power-up
without a computer. This requires a dedicated, read- and write-protected
`HMAC_UP` key in ESP32-S3 eFuse block `BLOCK_KEY5`. Programming that block is a
separate irreversible provisioning step. Firmware rejects persistent
provisioning until the protected key exists. Use `--stop` to pause for the
current boot, `--resume` to start the saved profile, and `--forget` to clear it
and disable automatic startup. To replace a certificate, stop the running
hotspot and provision the new matching pair. Keep trusting the intended CA
on clients. The hotspot profile and the removable vault use separate keys.
[ESP-IDF HMAC-backed NVS encryption](https://docs.espressif.com/projects/esp-idf/en/v5.5.6/esp32s3/api-reference/storage/nvs_encryption.html)

Connect a separate client to the hotspot and open `https://192.168.4.1/` after
trusting the intended certificate or issuing CA. Use a scoped client grant
created over UART. The `/v1/` API accepts small JSON POSTs and validates each
client with `X-Brain-Client` and `Authorization: Bearer TOKEN`. Protected
operations share the USB writer and check project scope before opening data.
The hotspot has no WAN forwarding. A trusted VPN gateway with a route to
the device and end-to-end certificate validation is a deployment requirement
for remote use. CGNAT, internet outages and power outages can affect reachability.
Keep the device API off public port forwarding.

To test a second physical device, run
`python tests/hardware/peer_hotspot.py --port PORT --output /path/to/new/private-folder`
from a local terminal. The bench creates a synthetic checkpoint, a temporary
read grant and a one-day test CA. Join your saved Wi-Fi network on the
second device, transfer the generated client zip privately, unzip it and run
`python3 peer_check.py` there. It verifies HTTPS and checkpoint bytes using
the accompanying CA file. ESP32 counters distinguish an external client
from the board's loopback test. The owner harness revokes the grant after
successful context and restore requests, then waits for the external denial.
The bundle contains a temporary synthetic-device access token. Discard it
after the test. [Curl certificate trust guide](https://curl.se/docs/sslcerts.html)

With the drive safely ejected from ESP Brain and mounted on a trusted computer,
run the snapshot tool against its `esp-brain` directory. The tool verifies
record manifests before encrypting the snapshot with AES-GCM and a separate
scrypt-derived recovery key. Restore to a new `esp-brain` directory on another
volume. It checks all files before publishing the restored directory.
Snapshots cover committed removable-storage records. Recreate client grants
and provisioning on the replacement device. [Authenticated encryption](https://cryptography.io/en/latest/hazmat/primitives/aead/) · [Scrypt](https://cryptography.io/en/latest/hazmat/primitives/key-derivation-functions/#scrypt)

```bash
python clients/snapshot.py create /mount/esp-brain /safe/location/vault.snapshot
python clients/snapshot.py restore /safe/location/vault.snapshot /new/mount/esp-brain
```

#### Sealed removable vault

Restore a verified snapshot into a fresh `esp-brain` folder on a second FAT32
drive using a separately generated 32-byte key. This encrypts notes,
provenance, and manifests with AES-256-GCM bound to each logical record path.
Keep the original drive until the replacement passes physical recovery tests.

```sh
python clients/vault_key.py /safe/location/vault.key
python clients/snapshot.py restore /safe/location/vault.snapshot /new/mount/esp-brain --vault-key-file /safe/location/vault.key
python clients/vault_key.py /safe/location/vault.key --port PORT
```

On insert or reboot, a sealed drive reports `LOCKED` until unlocked over
trusted owner UART. Software eject clears the key. Keep the key and a backup
copy in protected storage separate from the drive. Use `--vault-key-file`
when taking a new encrypted snapshot from a sealed vault on a trusted host.
An explicit restore without the flag produces a portable plaintext copy.
FAT32 directory structure, record IDs and approximate sizes remain visible.
Use synthetic data until physical recovery and deployment security are verified.

### M8 report and assistant clients

Use the [client guide](clients/README.md) for versioned REST, reviewed Codex or
Claude Code reports, manually selected ChatGPT excerpts, repository activity,
and read-only MCP configuration. The clients use the same scoped device API.
They work without a provider account. The MCP bridge serves the documented
2025-11-25 stdio protocol. Test coverage uses a synthetic HTTPS server with
certificate verification and permission failures. Commercial application
connections require separate verification. [MCP stdio transport](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports)

### M9 optional hybrid retrieval

The keyword engine remains the default. For up to four ASCII terms in a
32-character query, use `client-hybrid` with terms separated by `+`, or pass
`"hybrid":true` with a space-separated keyword string to REST context.
Hybrid mode scores lexical matches and fixed 128-bin quantized character
trigrams. It computes features from authorized canonical records as it scans,
up to 128 directory entries per collection. It uses no external embeddings,
vector store or API. Source hashes, history controls and budgets still apply.

`python tests/benchmarks/retrieval.py --port PORT` runs three synthetic
queries on the device, plus host SQLite full-text search and a simple host
catalog filter. Host timings begin after mounting and indexing. Device
timings include UART transfer. Keyword and hybrid runs use different query
terms and scan coverage. This comparison measures both complete workflows.
The fixture does not represent large-corpus performance, human retrieval
time or savings under a model-specific tokenizer.

On the isolated-topic bench run, both device modes ranked all three expected
reports first. Keyword mode took 892 ms median and returned 636 bytes.
Hybrid took 1,145 ms and returned 1,183 bytes. SQLite matched all three and
returned 165 bytes median in 0.03 ms, excluding index setup and I/O transfer.
On a populated test drive, the original one-page keyword scan missed all
three new reports. The updated four-page scan retrieved all three, with one
ranked first, at 2,781 ms median and 636 bytes. Hybrid ranked all three first
at 3,188 ms and 926 bytes. Use the exact inbox source selector for a known
report ID when it falls outside bounded discovery.

### M10 release validation

The [release evidence checklist](tests/RELEASE.md) covers repeatable ESP-IDF
builds, restore, scoped access, heap sampling and the end-to-end demo. The
bench uses a spare FAT32 drive and test data. Production deployment requires
the live provider lifecycle, independent client and recovery demonstration,
encrypted removable storage, and sustained hardware measurement.

## Contributing

Contributions, reproducible bug reports and design feedback are welcome.
See [CONTRIBUTING.md](CONTRIBUTING.md) for development expectations, testing
guidance, pull-request requirements and contribution licensing.

Never attach personal memories, tokens, Wi-Fi credentials or private logs to
issues or pull requests. Report suspected security issues privately through
GitHub's private vulnerability reporting feature if it is enabled for this
repository. Do not publish exploitable security details in a public issue.

## Acknowledgments, notices and license

Architecture inspiration: the **Pi Brain Runbook — General** supplied during
project planning, and [Karpathy's LLM Wiki pattern](https://gist.github.com/karpathy/442a6bf555914893e9891c11519de94f). Supporting technologies and references:

- [Espressif ESP-IDF](https://github.com/espressif/esp-idf) and its USB MSC host example
- [WireGuard](https://www.wireguard.com/)
- [llama.cpp](https://github.com/ggml-org/llama.cpp)
- [Ollama](https://github.com/ollama/ollama)
- [Model Context Protocol](https://modelcontextprotocol.io/)

ESP Brain is an independent project and is not affiliated with, endorsed by,
or sponsored by these projects or AI providers. Their names are used only to
identify the technologies and references.

**Project license:** ESP Brain's original contributions are licensed under
the [Apache License, Version 2.0](LICENSE). Copyright 2026 Dhruv Chhabra.
See [NOTICE](NOTICE) for project attribution and third-party licensing notes.

Third-party components, dependencies, tools, models, and services retain their
respective licenses and terms. The Apache-2.0 license for this repository does
not grant rights to third-party materials beyond the rights their own licenses
provide.
