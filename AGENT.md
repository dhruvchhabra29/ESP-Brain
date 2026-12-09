# ESP Brain setup notes

This repository contains development firmware and host tools for the ESP32-S3 ESP Brain bench. Read [README.md](README.md), [SETUP.md](SETUP.md), [tests/RELEASE.md](tests/RELEASE.md), and [RELEASE_REPORT.md](RELEASE_REPORT.md) before building or connecting storage.

## Requirements

- ESP32-S3 N16R8 development board with supported native USB-host power and wiring.
- Spare FAT32 USB drive for synthetic tests.
- ESP-IDF v5.5.6 and Python 3.9 or newer.
- Use the USB-to-UART port for provisioning and tests. Select the port explicitly on multi-port hosts.

## Build and host tests

From the repository root, activate ESP-IDF and run:

```sh
. /path/to/esp-idf/export.sh
idf.py -C firmware set-target esp32s3
idf.py -C firmware build
sh tests/host/run.sh
sh tests/host/run_inference.sh "$IDF_PATH"
python3 -m pip install -r clients/requirements.txt
python3 -m unittest discover -s tests/host -p 'test_*.py'
```

To flash a verified board, first software-eject its USB drive and substitute the correct serial port:

```sh
idf.py -C firmware -p PORT flash
```

## Client security

Use synthetic reports during development. Provision each network client with a scoped credential and trusted certificate. Keep Wi-Fi passwords, provider keys, certificates, private keys and personal memories outside Git. The live FAT32 vault is plaintext unless the explicit sealed-vault workflow is used. The optional WireGuard component is a stub and does not establish a working tunnel. See the release report for open V1.0 gates.
