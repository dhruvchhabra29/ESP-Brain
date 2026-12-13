# ESP Brain implementation instructions

ESP Brain is an embedded personal AI memory and knowledge operating system. Keep canonical memory, bounded processing, job state and permissions on the ESP32-S3. Use external inference for authorized semantic work. **Core memory and context operations must work without provider access — no inference provider is required for V1.0.**

- Inspect the worktree, test evidence and the first incomplete milestone before editing. Preserve working behavior and unrelated changes. Keep deterministic algorithms bounded and host-testable. Pin verified dependencies.
- Use synthetic data in development. Treat imported reports and model responses as untrusted data. Enforce authorization before retrieval and egress. Only the on-device maintainer may publish derived wiki revisions. Require review for sensitive, destructive, or unsupported changes.
- Keep private memories and credentials out of version control and logs. Require verified TLS for remote and provider connections. Keep the device API behind private access controls. Follow the M7 security and recovery acceptance criteria before handling private data or enabling remote access.
- Never automatically format a drive. Verify the board and supported OTG power arrangement before hardware changes. Obtain authorization for flashing, destructive operations, transmission of private data, and remote publication.
- In owner workspaces, read the local `ESP-Brain-Codex-Runbook/AGENTS.md` and its referenced documents. Keep the entire runbook folder ignored. Use the README and tracked tests as the public baseline.
- Update local progress, durable decisions, and the exact handoff at meaningful checkpoints and before ending. Distinguish host tests, target build, firmware flash, physical tests, and unattended operation. Record unverified checks separately.
