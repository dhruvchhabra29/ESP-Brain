"""Verify the M4 mock on the UART bench or explicitly send the synthetic HTTPS probe."""

import argparse
import getpass
import json
import re
import sys
import time
import warnings

import serial

from usb_persistence import expect, pause_hotspot, reset, resume_hotspot, send


STATUS = rb"NIM result=([a-z-]+) phase=[0-9]+ attempts=[0-9]+ requests=[0-9]+ reserved=[0-9]+ reported=[0-9]+ retry_at=[0-9]+"
HEAP = rb"NIM_HEAP minimum_internal=[0-9]+ free_internal=[0-9]+ elapsed_ms=[0-9]+"
DIAGNOSTIC = (rb"NIM_DIAG (?:wifi=(?:connected|timeout|disconnected reason=[0-9]+|driver esp=[0-9]+)"
              rb"|http=[0-9]+|transport=https-(?:open|write|headers|read)(?: esp=-?[0-9]+ tls=-?[0-9]+ verify=-?[0-9]+)?)")
RETRY = rb"NIM_RETRY next_utc=[0-9]+"
SCHEDULE = rb"NIM_SCHEDULE (?:stored|armed) due_utc=[0-9]+"
ACCESS_POINT = rb"NIM_AP ssid=((?:[0-9a-f]{2}){1,32}) rssi=(-?[0-9]+) channel=([0-9]+) auth=([0-9]+)"
WIFI_SECURITY = {0: "Open", 1: "WEP", 2: "WPA", 3: "WPA2", 4: "WPA/WPA2", 5: "Enterprise",
                 6: "WPA3", 7: "WPA2/WPA3", 8: "WAPI", 9: "OWE", 10: "WPA3 Enterprise"}
PERSONAL_WIFI = {3, 4, 6, 7, 11, 12}


def receive(port, pattern, timeout=15, access_points=None):
    deadline = time.monotonic() + timeout
    pending = bytearray()
    while time.monotonic() < deadline:
        chunk = port.read_until(b"\n", size=512)
        pending.extend(chunk)
        if not chunk.endswith(b"\n"):
            if len(pending) > 1024:
                raise RuntimeError("Unexpected NIM response line length")
            continue
        line = bytes(pending).strip()
        pending.clear()
        match = re.fullmatch(pattern, line)
        if match:
            return match
        if re.fullmatch(DIAGNOSTIC, line) or re.fullmatch(RETRY, line) or re.fullmatch(SCHEDULE, line):
            print(line.decode("ascii"), flush=True)
        if access_points is not None:
            ap = re.fullmatch(ACCESS_POINT, line)
            if ap:
                try:
                    ssid = bytes.fromhex(ap[1].decode("ascii")).decode("utf-8")
                except UnicodeDecodeError:
                    continue
                access_points.append((ssid, int(ap[2]), int(ap[3]), int(ap[4])))
        if line.startswith(b"ERR "):
            raise RuntimeError("The device rejected the probe command")
    raise TimeoutError("The ESP32 did not finish the NIM probe in time")


def submit(port, frame, command="nim-live"):
    if len(frame) > 1024:
        raise ValueError("The provisioning data exceeds the 1024-byte serial limit")
    send(port, f"{command} {len(frame)}")
    expect(port, f"BODY {len(frame)}".encode())
    port.write(frame)


def mock(port):
    reset(port)
    expect(port, b"usb_storage: READY")
    restore_hotspot = pause_hotspot(port)
    try:
        send(port, "nim-status")
        before = receive(port, STATUS)[0]
        send(port, "nim-mock")
        expect(port, b"NIM_MOCK passed")
        metrics = receive(port, HEAP)[0]
        # Invalid provisioning must never touch persistent counters or start Wi-Fi.
        submit(port, b'{"endpoint":"http://example.invalid/v1/chat/completions"}')
        if receive(port, STATUS)[1] != b"config":
            raise RuntimeError("Invalid provisioning was not rejected")
        receive(port, HEAP)
        send(port, "nim-status")
        if receive(port, STATUS)[0] != before:
            raise RuntimeError("The mock or rejected provisioning changed the live probe state")
    finally:
        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
        if restore_hotspot:
            resume_hotspot(port)
    print("M4 hardware mock passed. Invalid configuration rejected and persistent counters unchanged.")
    print(metrics.decode("ascii"))


def read_credentials():
    return read_wifi() | {"key": read_key()}


def private_prompt(prompt):
    # Abort on hosts without a terminal that can turn input echo off.
    with warnings.catch_warnings():
        warnings.simplefilter("error", getpass.GetPassWarning)
        try:
            return getpass.getpass(prompt)
        except (EOFError, getpass.GetPassWarning):
            raise ValueError("A private interactive terminal is required") from None


def read_wifi():
    return {"ssid": private_prompt("Wi-Fi SSID: "), "wifi_password": private_prompt("Wi-Fi password: ")}


def read_key():
    return private_prompt("Provider API key: ")


def request_live(port, provisioning, access_points=None, *, command="nim-live"):
    provisioning["utc"] = int(time.time())
    frame = bytearray(json.dumps(provisioning, separators=(",", ":")), "ascii")
    try:
        port.reset_input_buffer()
        submit(port, frame, command)
    finally:
        frame[:] = bytes(len(frame))
    status = receive(port, STATUS, timeout=160 if provisioning.get("retry") else 35, access_points=access_points)
    print(status[0].decode("ascii"), flush=True)
    print(receive(port, HEAP)[0].decode("ascii"), flush=True)
    return status[1]


def scan_wifi(port, command="nim-live"):
    found = []
    options = {"command": command} if command != "nim-live" else {}
    if request_live(port, {"wifi_scan": True}, access_points=found, **options) != b"ok":
        raise RuntimeError("The ESP32 Wi-Fi scan failed")
    # The driver returns strongest first. Group repeated broadcasts for the same name and security.
    unique = {}
    for ssid, rssi, channel, auth in found:
        unique.setdefault((ssid, auth), (ssid, rssi, channel, auth))
    return list(unique.values())


def pick_wifi(port, command="nim-live"):
    access_points = scan_wifi(port, command)
    print("\nNetworks found by the ESP32:", file=sys.stderr, flush=True)
    for i, (ssid, rssi, channel, auth) in enumerate(access_points, 1):
        label = WIFI_SECURITY.get(auth, f"security {auth}")
        print(f"  {i:2}. {ssid!r}  ({label}, channel {channel}, {rssi} dBm)", file=sys.stderr)
    if not access_points:
        print("  No visible networks found.", file=sys.stderr)
    while True:
        selection = input("Choose your network number or press Enter for manual entry: ").strip()
        if not selection:
            return read_wifi()
        if selection.isascii() and selection.isdecimal() and len(selection) <= 2:
            number = int(selection)
            if 0 < number <= len(access_points):
                ssid, _, _, auth = access_points[number - 1]
                if auth in PERSONAL_WIFI:
                    return {"ssid": ssid, "wifi_password": private_prompt("Wi-Fi password: ")}
        print("Choose a WPA2 or WPA3 personal network you have permission to use.", file=sys.stderr)


def live(port, args):
    provisioning = read_credentials()
    options = ("endpoint", "model", "input_limit", "output_limit", "daily_requests", "daily_tokens")
    provisioning.update((name, getattr(args, name)) for name in options if getattr(args, name) is not None)
    provisioning["disable_thinking"] = args.disable_thinking or not (args.model or args.endpoint)
    if args.source:
        provisioning.update(source=args.source, source_hash=args.source_hash)
    if args.retry:
        provisioning["retry"] = True
    try:
        return 0 if request_live(port, provisioning) == b"ok" else 1
    finally:
        provisioning.clear()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--live", action="store_true", help="Authorize one synthetic probe to the selected provider")
    parser.add_argument("--endpoint", help="HTTPS chat-completions URL")
    parser.add_argument("--model", help="Model ID for the selected endpoint")
    parser.add_argument("--source", help="Explicitly authorize transmission of this synthetic inbox report")
    parser.add_argument("--source-hash", help="Verified SHA-256 of the selected report")
    parser.add_argument("--retry", action="store_true", help="Allow bounded automatic retries of the authorized report")
    parser.add_argument("--disable-thinking", action="store_true", help="Send Nemotron's thinking override to a compatible endpoint")
    for name in ("input-limit", "output-limit", "daily-requests", "daily-tokens"):
        parser.add_argument(f"--{name}", type=int)
    args = parser.parse_args()
    if (args.source is None) != (args.source_hash is None) or (args.source and not args.live):
        parser.error("Use --source and --source-hash together with --live")
    if args.source and (not re.fullmatch("[0-9a-f]{32}", args.source)
                        or not re.fullmatch("[0-9a-f]{64}", args.source_hash)):
        parser.error("Invalid inbox ID or SHA-256")
    if args.retry and not args.source:
        parser.error("--retry requires a report ID and SHA-256")
    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    port.port = args.port
    port.dtr = port.rts = False
    with port:
        if args.live:
            return live(port, args)
        mock(port)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
