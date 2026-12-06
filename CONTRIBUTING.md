# Contributing to ESP Brain

Thank you for your interest in ESP Brain. Contributions, reproducible bug
reports, hardware validation results, and design feedback are welcome.

## Before you start

- Read the project overview and implementation status in [README.md](README.md).
- Check existing issues and pull requests before starting substantial work.
- For major architectural changes, open an issue first to discuss the proposal.
- Keep personal memories, API tokens, Wi-Fi credentials, private logs, and
  other sensitive information out of issues, commits, tests, and pull requests.

## Development expectations

- Keep changes focused and explain the problem they solve.
- Preserve the project's bounded-memory and deterministic-processing goals.
- Treat imported reports and model-generated content as untrusted input.
- Do not weaken authorization, provenance checks, integrity verification, or
  recovery behavior to make a test pass.
- Never add automatic drive formatting or destructive storage behavior.
- Document the exact board, ESP-IDF version, toolchain, and test environment
  when reporting hardware behavior.
- Pin new dependencies and verify that their licenses are compatible with
  the way they are used and distributed. Keep third-party license notices.

## Tests and verification

Run the host test suite from the repository root:

```bash
sh tests/host/run.sh
```

Build the firmware with the documented ESP-IDF version and target:

```bash
idf.py --version
idf.py -C firmware set-target esp32s3
idf.py -C firmware build
```

In your pull request, distinguish clearly between:
- Host tests
- Firmware compilation
- Firmware flashed to hardware
- Physical hardware tests
- Long-running or unattended tests

Do not describe a build or host test as a physical hardware validation.

Use synthetic data and a spare, backed-up drive for storage testing. Never
test destructive or recovery-sensitive behavior against your only copy of data.

## Pull requests

1. Fork the repository and create a focused feature branch.
2. Make the smallest coherent change that addresses the issue.
3. Add or update tests and documentation where appropriate.
4. Run the relevant checks and report their exact results.
5. Submit a pull request describing the motivation, implementation, limitations,
   hardware/software versions, and verification performed.

Be respectful and constructive in technical discussions.

## Licensing

By intentionally submitting a contribution for inclusion in ESP Brain, you
agree that, unless you explicitly state otherwise, your contribution is
provided under the [Apache License, Version 2.0](LICENSE). You retain
copyright in your contribution. This project does not require a separate
copyright assignment or a Contributor License Agreement at this time.

Third-party code and assets remain subject to their own licenses. Do not
submit material that you do not have the right to contribute under these terms.
