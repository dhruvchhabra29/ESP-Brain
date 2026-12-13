# ESP Brain clients

The command examples use `python3` for macOS and Linux. On Windows, use
`py -3` in place of `python3`.

The device API uses HTTPS and JSON POST requests. Provision an owner-signed
device certificate and a scoped grant using the firmware bench. Keep bearer
tokens in a password manager or an owner-only file outside Git. The default
endpoint is the hotspot at `https://192.168.4.1`. The certificate or issuing CA
passed as `--trust` must authenticate the selected address.

## REST operations

| POST path | Request fields beyond `project` | Response |
|---|---|---|
| `/v1/status` | None | Device storage state and API version |
| `/v1/search` | Optional `kind`, `topic`, `keyword` | Up to eight scoped matches from a bounded scan |
| `/v1/read` and `/v1/meta` | `id`, optional `kind` and `topic` | Exact record or metadata bytes |
| `/v1/context` | Optional `topic`, `keyword`, `source_id`, `budget`, `json`, `history`, `from`, `to` | Budgeted context package |
| `/v1/contribute` | `topic`, `source_id`, `title`, `body`, optional `created_at` and `evidence_date` | Durable receipt and replay flag |
| `/v1/checkpoint` | Same as context, with `topic` required | Durable checkpoint receipt |
| `/v1/restore` | `topic`, optional `id` | Exact chosen or latest checkpoint |
| `/v1/cache` | `id` | Answer backed by an authorized current revision |

Send `Authorization: Bearer TOKEN`, `X-Brain-Client: CLIENT` and
`Content-Type: application/json`. `kind` accepts `inbox` or `wiki`. Use POST bodies
for private query values. Most errors return a JSON `error` code. Handle
HTTP 429 by waiting at least the indicated `Retry-After` duration. The host
client paces requests and retries an explicit 1–5 second delay up to twice.
Record IDs and digests are hexadecimal.
The API supports 256–4096 bytes for context and up to 8192 UTF-8 bytes per
contribution. A replay with the same report content returns the same ID.
Choose `source_id` for an exact authorized inbox report regardless of its
position in directory scans. Use it without a keyword or hybrid ranking.
The same source selector works when creating a checkpoint. Over UART, put
`@SOURCE_ID` in the keyword position of `client-context` or `client-checkpoint`.

## Reviewed assistant reports

Have Codex, Claude Code, a local model or a human prepare the JSON below in
a local file. For ChatGPT or another service, select the messages to include
and review the generated report. This workflow uses explicit file inputs.

```json
{
  "contributor": "engineering-client",
  "source_id": "storage-checkpoint-1",
  "project": "example-project",
  "topic": "storage",
  "title": "Storage checkpoint",
  "created_at": "2026-12-07T07:00:00Z",
  "coverage_start": "2026-12-07",
  "coverage_end": "2026-12-07",
  "facts": ["A synthetic record was saved."],
  "decisions": [],
  "progress": ["Added a small storage fixture."],
  "next_steps": ["Verify the record after restart."],
  "questions": [],
  "evidence": ["Synthetic test report"],
  "access_limitations": ["Only the provided report was reviewed."],
  "uncertainty": ["Physical fault recovery remains open."]
}
```

```bash
python clients/report.py manual report.local.json > request.local.json
python clients/brainlink.py --client engineering-client --trust /path/to/device.pem contribute request.local.json
```

Use `null` for unknown dates. The device grant supplies the authenticated
contributor, and the submitted report preserves the declared contributor as
evidence. Use a stable source ID for retries. Use a new source ID for changed
content. After contribution, select an authorized project and request context
for the next assistant. Use a checkpoint if the receiving client must
restore exactly the same package later.

For repeatable repository reports, preview with `report.py repo`. The
`repo_sync.py` command accepts a local repository and explicit `--send`. Its
cursor moves after a matching durable receipt. It collects at most 12 local
commit subjects and hashes. A larger gap stops for smaller reviewed ranges.
The script can run from an owner-configured local task while that machine is
online. Keep cursor and preview files private.

## MCP

Register a stdio server in a compatible client with this command and a
read-only ESP Brain grant. Keep the token file owner-readable only.

```text
python /path/to/ESP-Brain/clients/mcp_server.py --client engineering-reader --project example-project --trust /path/to/device.pem --token-file /path/to/client.key
```

The bridge pins its tools to one project. It exposes context compilation,
search, and checkpoint restore by topic and optional ID. It treats returned
text as evidence. Standalone contribution uses
the reviewed REST workflow. See the client application's own instructions for
registering a stdio server. [MCP lifecycle](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle)

## Universal AI Context-Saving Protocol

ESP Brain V1.0 is provider-independent: no inference provider is required. The connected AI assistant provides intelligence; ESP Brain provides persistent memory. See [`docs/CHECKPOINT_PROTOCOL.md`](../docs/CHECKPOINT_PROTOCOL.md) for the full checkpoint schema and standard session workflow.

The existing REST operations support this protocol:

| Operation | Endpoint | Purpose |
|-----------|----------|---------|
| Save context checkpoint | `POST /v1/checkpoint` | Store a JSON context checkpoint (durable receipt) |
| Restore latest checkpoint | `POST /v1/restore` | Retrieve latest checkpoint by topic/ID |
| Compile project context | `POST /v1/context` | Budgeted context package from inbox + wiki |
| Submit source report | `POST /v1/contribute` | Durable receipt + replay flag |
| Search records | `POST /v1/search` | Find authorized inbox or wiki records |

All operations require scoped credentials, TLS verification, and bounded retries on HTTP 429.

### Codex integration

```bash
# Preview a checkpoint locally (review before sending)
python3 -m clients.codex_integration --project my-project --topic storage \
  --report-file codex_checkpoint.json --dry-run

# Submit the checkpoint to ESP Brain
python3 -m clients.codex_integration --project my-project --topic storage \
  --report-file codex_checkpoint.json --send --client my-contributor \
  --trust /path/to/device.pem
```

### Hermes integration

Hermes uses the MCP stdio bridge for read-only context access:

```bash
python clients/mcp_server.py --client hermes-reader --project my-project \
  --trust /path/to/device.pem --token-file /path/to/client.key
```

The MCP server exposes `brain_context`, `brain_search`, and `brain_restore` tools pinned to one project.

### Standard session workflow

1. **Startup:** Authenticate → identify project → retrieve latest checkpoint → retrieve project knowledge → continue
2. **During:** Save progress checkpoints → record decisions → preserve test results → update blockers
3. **End:** Summarize work → save checkpoint → record next action → verify durable storage
4. **Switching assistants:** Authenticate with separate credential → retrieve previous checkpoint → restore context → continue without accessing prior assistant's conversation

### Codex

```bash
python3 -m clients.codex_integration --project my-project --topic storage --report-file codex_report.json
```

### Claude Code

```bash
python3 -m clients.claude_integration --project my-project --topic storage --report-file claude_report.json
python3 -m clients.claude_integration --project my-project --topic auth --repository . --cursor-file cursor.json
```

Previewing leaves the Git cursor unchanged. The cursor advances only after the
device returns the correct report digest and size. Pass `--after FULL_GIT_SHA`
to seed a cursor. For preview after a saved cursor, specify the same client ID
used when submitting.

### ChatGPT import

```bash
python3 -m clients.chatgpt_import --project my-project --topic research --export-file conversations.json --interactive
python3 -m clients.chatgpt_import --project my-project --topic research --export-file conversations.json --conversation-ids conv1 conv2
```

Use `--interactive` to select individual messages. An invalid selection stops
the import. The parser accepts a conversation list or an object with a
`conversations` list. Keep the JSON file under 64 MiB and select short excerpts
that fit a report. User and assistant text is stored as reported evidence.

### Local models (Ollama, llama.cpp, vLLM)

Create a draft with an already running local model server. The context must
be UTF-8 and at most 16,000 bytes. Generation accepts loopback URLs and outputs
JSON for review. Choose `--provider ollama`, `llamacpp` or `vllm` to match
the server. Use `--base-url` if the server listens on a different local port.

```bash
python3 -m clients.local_model --project my-project --topic research \
  --generate --provider ollama --model my-installed-model --context-file context.txt > draft.json
python3 -m clients.local_model --project my-project --topic research \
  --report-file draft.json --send --client my-contributor --trust device.crt
```

Review and edit `draft.json` before the second command. Preserve its source
ID for retries of the same report. For a new report, omit its source ID to
derive a fresh one from its content.

### Quick manual notes

```bash
# Preview a synthetic note from command line
python3 -m clients.note --project my-project --topic storage --title "Backup strategy" \
  --content "Fact: Daily snapshots at 2AM. Decision: Use incremental. Next: Test restore."

# Note from file with prefixes (fact:, decision:, next:, etc.)
python3 -m clients.note --project my-project --topic auth --file session_notes.txt

# Note from stdin
echo "Fact: Server uses port 8080. Decision: Keep as is." | python3 -m clients.note --project my-project --topic config --stdin

# Preview without submitting
python3 -m clients.note --project my-project --topic research --title "Finding" --content "Fact: X works" --dry-run
```
