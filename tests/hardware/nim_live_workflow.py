"""Privately provision and test a synthetic BrainKeeper report with NVIDIA NIM."""

import argparse
import hashlib
import re
import secrets

import serial

from context_checkpoint import response
from nim_probe import pick_wifi, read_key, request_live
from usb_persistence import expect, pause_hotspot, reset, resume_hotspot, send
from vault_workflow import line_matching, upload


def fixture(marker):
    return (f"# Synthetic storage report {marker}\n"
            "The test fixture saved a 43-byte sample and restored identical bytes over USB.\n"
            "This is synthetic evidence for a hardware integration test.\n").encode()


def read_report(port, source, size):
    send(port, f"inbox-read {source}")
    port.timeout = 5
    try:
        original = port.read(size)
    finally:
        port.timeout = 0.25
    expect(port, f"INBOX_READ {source}".encode())
    return original


def verify_report(port, source, evidence):
    original = read_report(port, source, len(evidence))
    if original != evidence:
        raise RuntimeError("Synthetic report bytes differ from the saved evidence")


def workflow(port, credentials, source=None, digest=None):
    if source:
        evidence = read_report(port, source, len(fixture("0" * 10)))
        marker = re.match(rb"# Synthetic storage report ([0-9a-f]{10})\n", evidence)
        if not marker or evidence != fixture(marker[1].decode()) or hashlib.sha256(evidence).hexdigest() != digest:
            raise RuntimeError("The retained source is not the verified synthetic fixture")
    else:
        marker = secrets.token_hex(5)
        evidence = fixture(marker)
        digest = hashlib.sha256(evidence).hexdigest()
        source = upload(port, f"inbox-add nim-live fixture uart-bench {marker} - - "
                             f"{len(evidence)} Synthetic inference test", evidence, b"INBOX")
        verify_report(port, source, evidence)
    credentials.update(source=source, source_hash=digest, disable_thinking=True, input_limit=2048)
    try:
        outcome = request_live(port, credentials)
    finally:
        credentials.clear()
    verify_report(port, source, evidence)
    if outcome != b"ok":
        print(f"LIVE retained source={source} sha256={digest}", flush=True)
        return 1

    send(port, f"keeper-review {source}")
    draft = response(port, f"KEEPER_REVIEW {source}".encode())
    draft_hash = hashlib.sha256(draft).hexdigest()
    if source.encode() not in draft or digest.encode() not in draft:
        raise RuntimeError("Proposal provenance does not match the synthetic report")
    print(f"LIVE review source={source} draft_sha256={draft_hash}", flush=True)
    print("\nSynthetic evidence:\n" + evidence.decode(), flush=True)
    print("Proposed wiki entry:\n" + draft.decode(), flush=True)
    print("Review the proposal against the synthetic evidence before accepting it.", flush=True)
    if input("Publish the reviewed synthetic proposal? [y/N] ").strip().lower() != "y":
        print("LIVE pending-review", flush=True)
        return 0

    send(port, f"keeper-approve {source} {draft_hash}")
    expect(port, f"approved {draft_hash} -".encode())
    send(port, f"keeper-apply {source}")
    receipt = line_matching(port, rb"KEEPER " + source.encode() + rb" archived " +
                            draft_hash.encode() + rb" ([0-9a-f]{32})")
    revision = receipt[1].decode()
    send(port, "eject")
    expect(port, b"EJECTED safe to remove")
    reset(port)
    expect(port, b"usb_storage: READY")
    verify_report(port, source, evidence)
    send(port, f"keeper-status {source}")
    expect(port, f"KEEPER {source} archived {draft_hash} {revision}".encode())
    print(f"LIVE published revision={revision} reboot-readback=verified", flush=True)
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--wifi-only", action="store_true", help="Check Wi-Fi association without using NVIDIA")
    parser.add_argument("--resume", nargs=2, metavar=("SOURCE_ID", "SHA256"),
                        help="Retry the same verified synthetic fixture after the retry time")
    args = parser.parse_args()
    if args.resume and (not re.fullmatch(r"[0-9a-f]{32}", args.resume[0]) or
                        not re.fullmatch(r"[0-9a-f]{64}", args.resume[1])):
        parser.error("--resume requires a valid source ID and SHA-256")
    port = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    port.port = args.port
    port.dtr = port.rts = False
    with port:
        reset(port)
        expect(port, b"usb_storage: READY")
        restore_hotspot = pause_hotspot(port)
        try:
            while True:
                credentials = pick_wifi(port)
                print("Checking ESP32 Wi-Fi before requesting the NVIDIA key.", flush=True)
                try:
                    if request_live(port, credentials | {"wifi_only": True}) == b"ok":
                        print("LIVE Wi-Fi preflight passed.", flush=True)
                        if args.wifi_only:
                            return 0
                        credentials["key"] = read_key()
                        return workflow(port, credentials, *(args.resume or ()))
                finally:
                    credentials.clear()
                print("LIVE Wi-Fi preflight failed. Select a nearby 2.4 GHz WPA2 network.", flush=True)
                if input("Try another Wi-Fi network? [y/N] ").strip().lower() != "y":
                    return 1
        finally:
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
            if restore_hotspot:
                send(port, "link-status")
                status = line_matching(port, rb"LINK (inactive|active https://192\.168\.4\.1/)")[1]
                if status == b"inactive":
                    resume_hotspot(port)


if __name__ == "__main__":
    raise SystemExit(main())
