# ESP Brain — Known Limitations (V1.1.1)

## Physical Limitations

### Physical encrypted restoration — Unverified
No second USB drive available to test physical encrypted restoration of the vault.

### Off-network VPN access — Unverified
No gateway available. WireGuard stub only.

### Power consumption measurements — Unverified
No measurement equipment available.

### Full 24-hour stability — Pending
Bounded runs (3/3 cycles) passed. 30-minute stress test completed — checkpoint save/restore, retrieval, authentication all pass. Full 24-hour test not yet completed per owner decision.

### Physical full-vault test — Limited
Limited by UART throughput (~8s/record); 1000-record test infeasible via UART. Device index shows 1,401 indexed entries; 4 Genesis records physically read and verified.

### Physical Windows 10 testing — Pending
Requires owner's Windows 10 PC for physical acceptance testing. Cross-platform CI passes on Windows Server 2022, but this does not establish physical Windows 10 compatibility.

## Platform Support Limitations

| Platform | Status | Notes |
|----------|--------|-------|
| Windows ARM64 | Untested | No ARM64 Windows hardware available |
| WSL2 | Untested | Not required for native Windows support |
| macOS Intel | Untested | Tested on Apple Silicon M4 Pro only |
| Linux ARM64 | Untested | Includes Raspberry Pi — no hardware available |
| Python 3.14 | Known issue | cryptography library compatibility issue |

## Protocol Limitations

### HTTPS/TLS device API — Connection reset during TLS handshake
Blocks all MCP tool execution via hotspot. Limits agents to UART-based operations. Fix required in next firmware iteration.

## Performance Limitations

### Hybrid retrieval
Runs at ~8s worst case, leaving minimal ~2s margin against the 10s device deadline.

### Host serial latency
Adds ~15s overhead vs 10s device deadline (device meets internally).

## Security Model

- Project isolation enforced via ERR 403 on scope mismatch
- Client revocation enforced via ERR 401 on credential mismatch
- Per-project permissions: READ, CONTRIBUTE, MAINTAIN, ADMIN
- Exposed credentials are rotated via client-grant; old credentials rejected
- No TLS/wireless in V1.1; USB-only architecture
- Credentials stored with owner-only permissions (0o600 on Unix; user-scoped ACLs on Windows)

## Genesis Preservation

Genesis tag `v0.1.0-alpha` is preserved untouched. V1.1.1 builds on top without modifying Genesis.

## V1.0.0 and V1.1.0 Preservation

V1.0.0 and V1.1.0 releases are preserved. V1.1.1 does not overwrite existing release tags or force-push history.
