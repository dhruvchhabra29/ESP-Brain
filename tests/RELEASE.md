# ESP Brain release evidence

Use the known spare-drive bench and record the commit, board, ESP-IDF version,
SDK configuration, flashed image hashes and logs. The firmware and backup
tools are still intended for synthetic development data.

## Reproducible builds and host tests

Use ESP-IDF v5.5.6 and an initialized SDK environment. The reproducibility
setting excludes app and bootloader build timestamps. From a fixed checkout,
build twice into separate directories and compare the three flashed images.

```bash
sh tests/host/run.sh
sh tests/host/run_inference.sh "$IDF_PATH"
python3 -m unittest discover -s tests/host -p 'test_*.py'
sh tests/release_build.sh /absolute/path/to/new-build-root
```

The Python suite needs the versions in `clients/requirements.txt` and an
OpenSSL command for temporary TLS fixtures. Local test certificates have
synthetic identities and must be discarded after each test.

## Physical bench

1. Software-eject the attached drive before flashing the full build. Verify
   the bootloader, partition table and app hashes.
2. Run the storage, vault, client scope and checkpoint hardware workflows.
   Run `nim_probe.py` with no `--live` argument to confirm offline operation.
3. Run `keeper_workflow.py` and `health_cache.py` to exercise publication
   authorization, restart, evidence, expiry and scoped cache retrieval.
   The BrainKeeper fixture simulates one HTTP 503 and checks that a bounded
   retry stages a reviewable proposal before the attempt completes.
   Run `nim_schedule.py --port PORT self-test` to verify that a scheduled
   synthetic report survives reboot, respects its evidence digest, and
   stages a proposal after a simulated provider outage.
4. Run `hotspot_workflow.py` with the owner UART. Its synthetic certificate
   and grant test TLS and scoped requests on the board's own network stack.
   Run it with `--shared-uplink` to check direct hotspot service and unchanged
   inference counters around an upstream scan and failed association.
   Run `peer_hotspot.py --port PORT --output NEW_PRIVATE_DIRECTORY` to test a
   separate client over the saved Wi-Fi network. Use the private terminal for
   first-time passphrase setup and transfer only the generated zip to that client.
   Run its `peer_check.py` after joining the test hotspot. Preserve the sanitized
   `status.jsonl` and discard the temporary client bundle when the test ends.
   A separate Windows device passed scoped HTTPS context, checkpoint restore,
   and client revocation over the ESP32 hotspot.
5. Run `tests/benchmarks/retrieval.py` and record corpus, coverage and result
   bytes for keyword mode, hybrid mode and the host baselines.
6. Run `release_soak.py --port PORT --seconds 180` or longer. Record actual
   elapsed time, operation count, free-heap and storage-worker stack low-water marks. A short soak
   does not establish unattended stability or power efficiency.

## Deployment gates

- Run `tests/hardware/nim_live_workflow.py --port PORT` from a private terminal
  to verify NVIDIA authentication, proposal review and reboot readback using
  only synthetic evidence. Test provider outage and queued recovery separately.
  The ESP32-S3 bench passed one hosted request, reviewed publication and
  post-reboot provider-free context retrieval for the original and derived
  records. A revoked synthetic credential was denied.
- Provision a device hotspot with `clients/hotspot.py --persist` and a trusted
  certificate. Verify automatic hotspot startup after cold boot, including
  after transferring the UART-port power cable from the original computer
  to an independent 5 V supply. Power off the original computer, then verify
  a second authorized client can compile and restore context with
  `peer_check.py --restore-only`. Revoke the test grant and verify the denial.
  The owner confirmed that Windows verified scoped context and byte-exact
  checkpoint restoration with the board powered solely by a 5 V power bank
  and the original Mac off. After reconnecting UART, the synthetic grant was
  revoked and its checkpoint request was denied.
  Repeat through the intended private VPN gateway from a separate network.
- Run `python tests/hardware/backup_restore.py` for a host check across all six
  store collections. The optional source and restore volume flags target two
  explicitly selected mounted media. For board acceptance, restore a sealed
  vault onto independent physical FAT32 media and boot from it. Exercise
  locked state, wrong key, unlock, exact readback, an encrypted new write,
  eject, and recovery on the trusted host. Verify the credential lifecycle
  before storing private data.
   The `tests/hardware/sealed_vault.py` prepare and verify actions exercise
   this path on a second spare volume. The harness rejects an existing
   destination vault and never formats the target.
- Measure power with a suitable USB meter, VBUS behavior, peak memory under
  live traffic, physical storage faults and long-running stability. Record
  equipment and test duration. Review device exposure and update procedures
  before preparing a production release.
