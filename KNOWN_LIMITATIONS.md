# ESP Brain — Known Limitations (V1.0.0)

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

## Protocol Limitations

### HTTPS/TLS device API — Connection reset during TLS handshake
Blocks all MCP tool execution via hotspot. Limits Codex/Claude Code to instruction-assisted mode via UART. Fix required in next firmware iteration.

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
- No TLS/wireless in V1.0; USB-only architecture

## Genesis Preservation

Genesis tag `v0.1.0-alpha` is preserved untouched. V1.0.0 builds on top without modifying Genesis.
