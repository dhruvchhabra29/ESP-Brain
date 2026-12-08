"""Queue or arm one authorized synthetic BrainKeeper report over the owner UART."""

import argparse
import hashlib
import json
import re
import secrets
import sys
import time

import serial

from context_checkpoint import response
from nim_probe import HEAP, pick_wifi, read_key, receive, request_live, submit
from usb_persistence import expect, reset, send
from vault_workflow import line_matching, upload


STATUS = rb"NIM result=([a-z-]+) phase=[0-9]+ attempts=([0-9]+) requests=[0-9]+ reserved=[0-9]+ reported=[0-9]+ retry_at=[0-9]+"
QUEUE = rb"NIM_SCHEDULE (?:empty|(?:queued|armed|complete|paused|failed) due_utc=[0-9]+)"


def schedule(port, fields, timeout=20):
    provisioning = {**fields, "utc": int(time.time())}
    frame = bytearray(json.dumps(provisioning, separators=(",", ":")), "ascii")
    provisioning.clear()
    try:
        submit(port, frame, "nim-schedule")
    finally:
        frame[:] = bytes(len(frame))
    status = receive(port, STATUS, timeout=timeout)
    receive(port, HEAP)
    return status[1], int(status[2])


def ticket_status(port):
    send(port, "nim-schedule-status")
    return line_matching(port, QUEUE)[0]


def clear(port):
    send(port, "nim-schedule-clear")
    expect(port, b"NIM schedule cleared")


def self_test(port):
    if ticket_status(port) != b"NIM_SCHEDULE empty":
        raise RuntimeError("A scheduled report already exists")
    marker = secrets.token_hex(6)
    body = f"# Synthetic scheduled report\nThe ESP Brain fixture persisted evidence {marker}.\n".encode()
    report = upload(port, f"inbox-add schedule-bench recovery uart {marker} - - "
                    f"{len(body)} Scheduled report fixture", body, b"INBOX")
    due = int(time.time()) + 40
    ticket = {"source": report, "source_hash": hashlib.sha256(body).hexdigest(),
              "schedule_at": due, "mock_report": True}
    try:
        if schedule(port, {**ticket, "arm": True}) != (b"config", 0):
            raise RuntimeError("An unqueued schedule accepted inference")
        outcome, attempts = schedule(port, ticket)
        if outcome != b"ok" or attempts != 0:
            raise RuntimeError(f"The durable schedule returned {outcome.decode('ascii')} with {attempts} attempts")
        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
        reset(port)
        expect(port, b"usb_storage: READY")
        if ticket_status(port) != f"NIM_SCHEDULE queued due_utc={due}".encode():
            raise RuntimeError("The exact schedule did not survive reboot")
        wrong = {**ticket, "source_hash": "0" * 64, "arm": True}
        if schedule(port, wrong) != (b"config", 0):
            raise RuntimeError("The scheduler accepted different evidence")
        wrong = {**ticket, "input_limit": 4096, "arm": True}
        if schedule(port, wrong) != (b"config", 0):
            raise RuntimeError("The scheduler accepted different inference settings")
        outcome, attempts = schedule(port, {**ticket, "arm": True}, timeout=200)
        if outcome != b"ok" or attempts != 2:
            raise RuntimeError("The scheduled mock did not recover after one retry")
        if ticket_status(port) != f"NIM_SCHEDULE complete due_utc={due}".encode():
            raise RuntimeError("The schedule did not record completion")
        send(port, f"keeper-review {report}")
        draft = response(port, f"KEEPER_REVIEW {report}".encode())
        if b"Synthetic provider proposal" not in draft:
            raise RuntimeError("The scheduled proposal was not staged for review")
        if schedule(port, {**ticket, "arm": True}) != (b"ok", 0):
            raise RuntimeError("A completed schedule performed another attempt")
        clear(port)
        if ticket_status(port) != b"NIM_SCHEDULE empty":
            raise RuntimeError("Clearing the schedule did not remove the ticket")
    finally:
        if ticket_status(port) != b"NIM_SCHEDULE empty":
            clear(port)
        send(port, "eject")
        expect(port, b"EJECTED safe to remove")
    print("Synthetic schedule survived reboot, rejected different evidence, recovered from a mock outage, and staged a proposal.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    commands = parser.add_subparsers(dest="action", required=True)
    for name in ("status", "clear", "self-test"):
        commands.add_parser(name)
    for name in ("queue", "arm"):
        command = commands.add_parser(name)
        command.add_argument("source")
        command.add_argument("sha256")
        command.add_argument("due_utc", type=int, help="UTC date as Unix epoch seconds")
    args = parser.parse_args()
    if args.action in ("queue", "arm") and (
        not re.fullmatch(r"[0-9a-f]{32}", args.source) or not re.fullmatch(r"[0-9a-f]{64}", args.sha256)
    ):
        parser.error("Use a verified inbox ID and SHA-256")
    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    port.port, port.dtr, port.rts = args.port, False, False
    with port:
        if args.action == "status":
            print(ticket_status(port).decode("ascii"))
        elif args.action == "clear":
            clear(port)
            print("Schedule cleared")
        elif args.action == "self-test":
            reset(port)
            expect(port, b"usb_storage: READY")
            self_test(port)
        else:
            fields = {"source": args.source, "source_hash": args.sha256, "schedule_at": args.due_utc,
                      "disable_thinking": True, "input_limit": 2048}
            try:
                if args.action == "arm":
                    fields.update(pick_wifi(port, command="nim-uplink"), arm=True)
                    if request_live(port, {"ssid": fields["ssid"], "wifi_password": fields["wifi_password"],
                                           "wifi_only": True}, command="nim-uplink") != b"ok":
                        raise RuntimeError("The ESP32 could not join the selected uplink")
                    fields["key"] = read_key()
                wait = max(0, args.due_utc - int(time.time())) + 165 if args.action == "arm" else 20
                outcome, attempts = schedule(port, fields, timeout=wait)
            finally:
                fields.clear()
            print(f"Scheduled report {outcome.decode('ascii')}, attempts={attempts}")
            return 0 if outcome == b"ok" else 1
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (RuntimeError, ValueError, EOFError, OSError) as error:
        raise SystemExit(str(error)) from None
