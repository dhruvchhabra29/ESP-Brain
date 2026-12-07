"""Provision the physically connected ESP Brain's RAM-only HTTPS hotspot."""

import argparse
import getpass
import json
import time
from pathlib import Path

import serial


def connect(port):
    connection = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    connection.port = port
    connection.dtr = connection.rts = False
    connection.open()
    return connection


def expect(connection, marker, timeout=12):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = connection.read_until(b"\n", 512).strip()
        if line.endswith(marker):
            return
        if line.startswith(b"ERR "):
            raise RuntimeError(line.decode("ascii", errors="replace"))
    raise TimeoutError(f"Missing response: {marker.decode('ascii')}")


def start(connection, ssid, password, certificate, key, *, peer_audit=False):
    frame = bytearray(json.dumps({
        "ssid": ssid, "password": password, "certificate": certificate, "key": key,
        "peer_audit": peer_audit,
    }, separators=(",", ":")).encode())
    try:
        if len(frame) > 4096:
            raise ValueError("Provisioning frame exceeds 4096 bytes. Use a compact EC certificate and key.")
        connection.reset_input_buffer()
        connection.write(f"link-start {len(frame)}\n".encode())
        expect(connection, f"BODY {len(frame)}".encode())
        connection.write(frame)
        expect(connection, b"LINK active https://192.168.4.1/")
    finally:
        frame[:] = bytes(len(frame))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--stop", action="store_true")
    parser.add_argument("--ssid", default="ESP Brain")
    parser.add_argument("--certificate", type=Path)
    parser.add_argument("--key", type=Path)
    args = parser.parse_args()
    if not args.stop and not (args.certificate and args.key):
        parser.error("Supply certificate and private-key files for start")
    with connect(args.port) as connection:
        if args.stop:
            connection.write(b"link-stop\n")
            expect(connection, b"LINK inactive")
            print("Hotspot stopped")
        else:
            start(connection, args.ssid, getpass.getpass("Hotspot passphrase: "),
                  args.certificate.read_text(), args.key.read_text())
            print("Hotspot started at https://192.168.4.1/")


if __name__ == "__main__":
    main()
