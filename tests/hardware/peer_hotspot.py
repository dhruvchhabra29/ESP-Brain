"""Prepare a private ESP Brain hotspot and observe the second-device test on UART."""

import argparse
import hashlib
import json
import os
import secrets
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

from context_checkpoint import save_checkpoint
from usb_persistence import expect, pause_hotspot, reset, resume_hotspot, send
from vault_workflow import line_matching, upload

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from clients.hotspot import connect, hotspot_network, start


PEERS = rb"LINK_PEERS stations=([0-9]+) context=([0-9]+) restore=([0-9]+) denied=([0-9]+)"
ENDPOINT = "https://192.168.4.1/"


def certificate(directory):
    ca, ca_key = directory / "peer-ca.pem", directory / "ca.key"
    leaf, key = directory / "board.pem", directory / "board.key"
    request, extension = directory / "board.csr", directory / "board.ext"
    ca_name = "ESP Brain Bench " + secrets.token_hex(3)
    extension.write_text(
        "basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\n"
        "extendedKeyUsage=serverAuth\nsubjectAltName=IP:192.168.4.1\n"
        "authorityKeyIdentifier=keyid,issuer\nsubjectKeyIdentifier=hash\n"
    )

    def openssl(*args):
        subprocess.run(["openssl", *map(str, args)], check=True, capture_output=True)

    openssl("req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
            "-nodes", "-days", "1", "-subj", f"/CN={ca_name}",
            "-addext", "basicConstraints=critical,CA:TRUE,pathlen:0",
            "-addext", "keyUsage=critical,keyCertSign,cRLSign",
            "-out", ca, "-keyout", ca_key)
    openssl("req", "-new", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes",
            "-subj", "/CN=192.168.4.1", "-out", request, "-keyout", key)
    openssl("x509", "-req", "-in", request, "-CA", ca, "-CAkey", ca_key,
            "-set_serial", f"0x{secrets.token_hex(16)}", "-days", "1", "-extfile", extension, "-out", leaf)
    openssl("verify", "-CAfile", ca, "-verify_ip", "192.168.4.1", leaf)
    return ca, leaf, key, ca_name


def peers(port):
    send(port, "link-peers")
    return tuple(int(count) for count in line_matching(port, PEERS).groups())


def record(path, event, **metrics):
    with path.open("a", encoding="utf-8") as output:
        print(json.dumps({"event": event, **metrics}), file=output, flush=True)


def observe(port, timeout, condition):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        counts = peers(port)
        if condition(*counts):
            return dict(zip(("stations", "context", "restore", "denied"), counts, strict=True))
        time.sleep(1)
    raise TimeoutError("Timed out waiting for the expected HTTPS requests from a second device")


def write_bundle(output, ca, config):
    files = output / "client"
    files.mkdir(mode=0o700)
    shutil.copyfile(ca, files / "peer-ca.pem")
    for name in ("peer_check.py", "brainlink.py", "private_input.py"):
        shutil.copyfile(ROOT / "clients" / name, files / name)
    (files / "fixture.json").write_text(json.dumps(config), encoding="utf-8")
    (files / "fixture.json").chmod(0o600)
    subprocess.run(["openssl", "x509", "-in", str(ca), "-outform", "DER",
                    "-out", str(files / "peer-ca.cer")], check=True, capture_output=True)
    package = output / "esp-brain-peer.zip"
    with zipfile.ZipFile(package, "x", compression=zipfile.ZIP_DEFLATED) as archive:
        for file in sorted(files.iterdir()):
            archive.write(file, file.name)
    package.chmod(0o600)
    return package


def workflow(port, output, timeout, ssid, password):
    summary = output / "status.jsonl"
    run = secrets.token_hex(4)
    project, topic = f"peer-test-{run}", "storage"
    author, reader = f"peer-author-{run}", f"peer-reader-{run}"
    author_token, token = secrets.token_hex(32), secrets.token_hex(32)
    granted = set()
    active = False

    def grant(client, access_token, role):
        digest = hashlib.sha256(access_token.encode()).hexdigest()
        send(port, f"client-grant {client} {project} {role} {digest}")
        expect(port, f"CLIENT_GRANTED {client}".encode())
        granted.add(client)

    def revoke(client):
        send(port, f"client-revoke {client}")
        expect(port, f"CLIENT_REVOKED {client}".encode())
        granted.remove(client)

    with tempfile.TemporaryDirectory(prefix="esp-brain-peer-key-") as keys:
        ca, leaf, key, ca_name = certificate(Path(keys))
        reset(port)
        expect(port, b"usb_storage: READY")
        restore_hotspot = pause_hotspot(port)
        try:
            fixture = b"# Peer test\nThe ESP Brain synthetic archive is available offline.\n"
            source = upload(port, f"inbox-add {project} {topic} uart {run} - - "
                                  f"{len(fixture)} Secondary client fixture", fixture, b"INBOX")
            grant(author, author_token, "read-contribute")
            checkpoint, digest, _ = save_checkpoint(
                port, f"client-checkpoint {author} {author_token} {project} {topic} @{source} json 2048 current"
            )
            revoke(author)
            grant(reader, token, "read")
            package = write_bundle(output, ca, {
                "project": project, "topic": topic, "client": reader, "token": token,
                "source": source, "checkpoint": checkpoint, "checkpoint_hash": digest,
            })
            start(port, ssid, password, leaf.read_text(), key.read_text(), peer_audit=True)
            active = True
            record(summary, "ready")
            print(f"Join this Wi-Fi on your second device\n  Network  {ssid}", flush=True)
            print(f"Transfer only this client bundle to that device\n  {package}", flush=True)
            print("Unzip the bundle and run python3 peer_check.py in the extracted folder.", flush=True)
            print(f"Browser alternative: use the independently transferred CA ({ca_name}) to trust {ENDPOINT}.", flush=True)
            print(f"  Client ID  {reader}\n  Access token  {token}\n  Project  {project}\n  Topic  {topic}", flush=True)
            print("Run Compile context, then Restore checkpoint. After the owner reports revocation, run Restore checkpoint again.",
                  flush=True)
            counts = observe(port, timeout, lambda stations, context, restore, denied: stations and context and restore)
            record(summary, "verified-peer", **counts)
            print("The ESP32 received context and restore from a connected external client.", flush=True)
            revoke(reader)
            print("Credential revoked. Retry Restore checkpoint on the second device.", flush=True)
            counts = observe(port, 120, lambda stations, context, restore, denied: stations and denied)
            record(summary, "verified-revocation", **counts)
            print("The ESP32 denied the revoked external request. Test passed.", flush=True)
        finally:
            if active:
                send(port, "link-stop")
                expect(port, b"LINK inactive")
            for client in sorted(granted):
                revoke(client)
            send(port, "eject")
            expect(port, b"EJECTED safe to remove")
            if restore_hotspot:
                resume_hotspot(port)
            record(summary, "closed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--output", required=True, type=Path, help="New private folder for the temporary client bundle")
    parser.add_argument("--timeout", type=int, default=480)
    parser.add_argument("--ssid", help="Wi-Fi name when creating the shared private hotspot profile")
    args = parser.parse_args()
    if not 30 <= args.timeout <= 1800:
        parser.error("Wait time must be between 30 and 1800 seconds")
    os.umask(0o077)
    try:
        ssid, password = hotspot_network(args.ssid)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    args.output.mkdir(mode=0o700)
    with connect(args.port) as port:
        workflow(port, args.output, args.timeout, ssid, password)


if __name__ == "__main__":
    main()
