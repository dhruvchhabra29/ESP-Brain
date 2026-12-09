"""Write one synthetic record, verify it after reboot, then safely eject."""

import argparse
import hashlib
import secrets
import time

import serial


NOTE = b"# ESP Brain M1\nSynthetic USB storage test.\n"
DIGEST = hashlib.sha256(NOTE).hexdigest()


def reset(port):
    port.reset_input_buffer()
    port.reset_output_buffer()
    # Do NOT toggle RTS - it causes hardware reset on ESP32-S3 (connected to EN pin)
    # port.rts = True
    # time.sleep(0.15)
    # port.rts = False
    # Send a newline to get a fresh prompt
    port.write(b"\n")
    time.sleep(0.1)
    port.reset_input_buffer()


def send(port, command):
    port.write(command.encode("ascii") + b"\n")


def expect(port, expected, budget=15):
    deadline = time.monotonic() + budget
    line = bytearray()
    while time.monotonic() < deadline:
        line.extend(port.read_until(b"\n", size=256))
        if not line.endswith(b"\n"):
            if len(line) > 1024:
                raise RuntimeError("Unexpected serial line length")
            continue
        current = bytes(line).strip()
        line.clear()
        if current.endswith(expected):
            return
        if current.startswith(b"ERR "):
            raise RuntimeError(current.decode("ascii", errors="replace"))
    raise TimeoutError(f"Missing UART marker {expected.decode('ascii')}")


def pause_hotspot(port):
    send(port, "link-status")
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        status = port.readline().strip()
        if status == b"LINK inactive":
            return False
        if status == b"LINK active https://192.168.4.1/":
            send(port, "link-stop")
            expect(port, b"LINK inactive")
            return True
    raise TimeoutError("Missing hotspot status")


def resume_hotspot(port):
    send(port, "link-resume")
    expect(port, b"LINK active https://192.168.4.1/")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="ESP32 USB-to-UART port")
    args = parser.parse_args()
    record_id = secrets.token_hex(16)
    receipt = f"{record_id} {DIGEST} {len(NOTE)}".encode("ascii")

    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=2)
    port.port = args.port
    port.dtr = False
    port.rts = False
    with port:
        reset(port)
        expect(port, b"usb_storage: READY")
        send(port, f"save-demo {record_id}")
        expect(port, b"SAVED " + receipt)
        send(port, f"save-demo {record_id}")
        expect(port, b"REPLAY " + receipt)

        reset(port)
        expect(port, b"usb_storage: READY")
        send(port, f"read {record_id}")
        port.timeout = 5
        readback = port.read(len(NOTE))
        port.timeout = 0.25
        if readback != NOTE:
            raise RuntimeError("Reboot readback did not match the synthetic note bytes")
        expect(port, b"READ " + receipt)
        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
        send(port, f"read {record_id}")
        expect(port, b"ERR 503 storage unavailable")

    print(f"Save, replay, reboot readback and safe eject passed for {record_id}")
    print(f"SHA-256 {DIGEST}")


if __name__ == "__main__":
    main()
