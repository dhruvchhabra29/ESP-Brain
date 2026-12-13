# ESP Brain V1.0 — Flash Instructions

**Version:** v1.0.0 — Universal AI Memory  
**Target:** ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM)  
**ESP-IDF:** v5.5.6

## Prerequisites

- ESP32-S3 N16R8 board with USB-host power arrangement
- Spare FAT32 USB drive for synthetic testing
- ESP-IDF v5.5.6 installed and `export.sh` sourced
- Python 3.9+ with `pyserial` installed

## Build from Source

```sh
# Activate ESP-IDF environment
. /path/to/esp-idf/export.sh

# From the repository root
idf.py -C firmware set-target esp32s3
idf.py -C firmware build

# Verify build artifacts
ls -la firmware/build/bootloader/bootloader.bin \
       firmware/build/partition_table/partition-table.bin \
       firmware/build/esp_brain.bin

# Verify checksums
sha256sum firmware/build/bootloader/bootloader.bin \
          firmware/build/partition_table/partition-table.bin \
          firmware/build/esp_brain.bin
```

## Flash Firmware

```sh
# Select the correct serial port for your board
PORT=/dev/cu.usbmodemXXXXXXXX

idf.py -C firmware -p "$PORT" flash
```

Or manually with esptool.py:

```sh
python -m esptool --chip esp32s3 -p "$PORT" -b 460800 \
  --before default_reset --after hard_reset write_flash \
  --flash_mode dio --flash_freq 80m --flash_size 16MB \
  0x0 firmware/build/bootloader/bootloader.bin \
  0x8000 firmware/build/partition_table/partition-table.bin \
  0x10000 firmware/build/esp_brain.bin
```

## Flash Addresses

| Artifact | Address | Purpose |
|----------|---------|---------|
| bootloader.bin | 0x0000 | Second-stage bootloader |
| partition-table.bin | 0x8000 | Partition table |
| esp_brain.bin | 0x10000 | Application firmware |

## Verify After Flash

```sh
# Read back and compare bootloader
python -m esptool --chip esp32s3 -p "$PORT" -b 921600 \
  read_flash 0x0000 0x5000 bootloader_readback.bin
sha256sum bootloader.bin bootloader_readback.bin
```

## Device Connection

Connect to the device console:
```sh
idf.py -C firmware -p "$PORT" monitor
```

Or use pyserial directly:
```sh
python3 -c "import serial; s=serial.Serial('$PORT',115200); print(s.read(100))"
```

## Hardware Safety

- **Never automatically format a drive.** Verify the board and supported OTG power arrangement before hardware changes.
- **Do not use a production drive** for bench tests.
- **Confirm serial port selection** — flashing to the wrong device can corrupt unrelated hardware.

## Troubleshooting

- **Device not detected:** Check USB cable, board power, and serial port permissions
- **Flash fails:** Try `--before default_reset --after hard_reset` or press the BOOT button during flash
- **Serial console garbled:** Ensure 115200 baud, 8N1, no flow control
