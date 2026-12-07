"""Sample real ESP32 storage availability and heap during an offline bench soak."""

import argparse
import json
import statistics
import time

from usb_persistence import expect, reset, send
from vault_workflow import line_matching

import serial


METRICS = (rb"METRICS uptime_ms=(\d+) internal_free=(\d+) internal_min=(\d+) "
           rb"psram_free=(\d+) psram_min=(\d+) storage_stack_free=(\d+)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--seconds", type=int, default=180)
    parser.add_argument("--interval", type=int, default=10)
    args = parser.parse_args()
    if not 1 <= args.interval <= args.seconds <= 86400:
        parser.error("Use an interval of at least one second and a duration of at most one day")
    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    port.port = args.port
    port.dtr = port.rts = False
    samples = []
    with port:
        reset(port)
        expect(port, b"usb_storage: READY")
        started = time.monotonic()
        try:
            while not samples or time.monotonic() - started < args.seconds:
                send(port, "status")
                expect(port, b"STATE READY")
                send(port, "health inbox 0 -")
                line_matching(port, rb"HEALTH checked=[0-9]+ corrupt=0 .*")
                send(port, "metrics")
                current = tuple(map(int, line_matching(port, METRICS).groups()))
                if samples and current[0] <= samples[-1][0]:
                    raise RuntimeError("Device restarted during soak")
                samples.append(current)
                remaining = args.seconds - (time.monotonic() - started)
                if remaining > 0:
                    time.sleep(min(args.interval, remaining))
        finally:
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
    print(json.dumps({
        "duration_seconds": round(time.monotonic() - started, 1),
        "samples": len(samples),
        "minimum_internal_free_since_boot": min(row[2] for row in samples),
        "minimum_psram_free_since_boot": min(row[4] for row in samples),
        "median_internal_free_at_sample": int(statistics.median(row[1] for row in samples)),
        "median_psram_free_at_sample": int(statistics.median(row[3] for row in samples)),
        "minimum_storage_stack_free_since_boot": min(row[5] for row in samples),
    }, indent=2))


if __name__ == "__main__":
    main()
