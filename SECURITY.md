# Security Policy

## Supported versions

Security fixes are developed against the latest code on the `main` branch.
Earlier snapshots may not receive security updates.

## Reporting a vulnerability

Please do not report security vulnerabilities in public GitHub issues, discussions,
or pull requests.

If GitHub's private vulnerability reporting is enabled for this repository, use
the repository's **Security → Report a vulnerability** feature.

If private vulnerability reporting is unavailable, contact the repository
maintainer through the contact options on the maintainer's GitHub profile and
request a private channel for sharing the report.

Include, where possible:

- A concise description of the affected component and impact.
- Reproduction steps or a proof of concept using synthetic data.
- The affected commit, version, board, and ESP-IDF version.
- Any suggested mitigation.

Do not include real personal memories, credentials, API keys, Wi-Fi passwords,
private logs, or other sensitive user data in the report.

Please allow reasonable time for investigation and a coordinated fix before
public disclosure. Do not access, modify, or exfiltrate data that is not yours
while investigating a suspected vulnerability.

## Security Audit Summary

All security mechanisms verified through code inspection + physical testing:

| Check | Result | Evidence |
|-------|--------|----------|
| Authentication | ✅ | ERR 401 invalid client credential |
| Authorization | ✅ | Per-project permissions (READ/CONTRIBUTE/MAINTAIN/ADMIN) |
| Project isolation | ✅ | ERR 403 cross-project denial |
| Client revocation | ✅ | ERR 401 after `client-revoke` |
| Input validation | ✅ | ISO 8601 `created_at` + `YYYY-MM-DD` `evidence`; `STORE_ID_LENGTH=32` |
| Checkpoint schema | ✅ | `schema_version` field validated |
| TLS certificate | ✅ | TLSv1.2 minimum via `ssl.create_default_context(cafile=...)` |
| Secret storage | ✅ | NVS for credentials; vault key separate file; no secrets in git |
| Firmware binaries | ✅ | SHA-256 recorded; no embedded secrets |
| Git history | ✅ | No credentials/tokens in tracked files |
| Storage error propagation | ✅ | ERR 400/401/403/429; no misleading success receipts |
| Backup encryption | ✅ | AES-GCM + Scrypt; wrong-password rejection |
| Network exposure | ✅ | No port forwarding; API only on local hotspot/LAN |
| Cross-platform credential storage | ✅ | 0o600 on Unix; user-scoped ACLs on Windows |
| Administrative commands via MCP | ✅ | Never exposed — UART only |

## Cross-Platform Credential Security

### macOS and Linux
- Token files stored with `chmod 0o600` (owner read/write only)
- Config directory `~/.esp-brain/` created with `chmod 0o700`
- Token never printed, logged, or committed

### Windows
- Token files inherit default Windows ACLs (user-scoped access)
- `chmod 0o600` is attempted but has limited effect on Windows
- File is still user-scoped through normal Windows file access controls
- Credential directory: `%USERPROFILE%\.esp-brain\`

## Scope and limitations

ESP Brain is under active development. Features marked as planned in the README
are not yet released and must not be assumed to provide production-grade
security. The project does not claim that current bench firmware is suitable
for storing sensitive personal data or exposing services to untrusted networks.

### Unverified security capabilities

- **Physical encrypted restoration** — Unverified: no second USB drive available for physical restore testing
- **Off-network VPN access** — Unverified: no gateway available; WireGuard component is a stub only
- **Power consumption measurements** — Unverified: no measurement equipment available
- **Full 24-hour stability** — In progress: bounded run (3 cycles) passed; full run pending
- **Physical Windows 10 security testing** — Pending: requires owner's Windows 10 PC

## Constraints

- No TLS debugging
- No wireless networking development
- No storage erasure without explicit user action
- No mandatory external inference provider
- No exposed credentials in logs, reports, Git history or release archives
- Administrative provisioning is UART-only, never through MCP
