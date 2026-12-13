"""Provision the physically connected ESP Brain's HTTPS hotspot."""

import argparse
import json
import os
import platform
import stat
import subprocess
import tempfile
import time
from pathlib import Path

import serial
import portalocker

if __package__:
    from .private_input import read_secret
else:
    from private_input import read_secret

DEFAULT_SSID = "ESP Brain"

UART_LOCK_PATH = str(Path.home() / ".esp-brain" / "uart.lock")


def validate_network(ssid, password):
    if not isinstance(ssid, str) or not ssid.isprintable() or not 1 <= len(ssid.encode()) <= 32:
        raise ValueError("The hotspot name must be 1–32 printable UTF-8 bytes")
    if not isinstance(password, str) or not 12 <= len(password) <= 63 or any(
        not " " <= character <= "~" for character in password
    ):
        raise ValueError("Use a Wi-Fi passphrase of 12–63 printable ASCII characters")
    return ssid, password


def _validate_windows_private(filepath: Path) -> None:
    """Verify a file is private to the current user on Windows using ACLs.

    Windows does not use Unix permission bits (st_mode). Instead, file access
    is controlled by ACLs. This function uses icacls to verify that only the
    current user has access to the file, equivalent to Unix 0o600.
    """
    username = os.environ.get("USERNAME", "")
    if not username:
        return
    try:
        result = subprocess.run(
            ["icacls", str(filepath)],
            capture_output=True, text=True, check=False,
        )
        output = (result.stdout + result.stderr).upper()
        # Reject files accessible by Everyone, BUILTIN\Users, or Authenticated Users
        for identity in ("EVERYONE", "BUILTIN\\\\USERS", "NT AUTHORITY\\\\AUTHENTICATED USERS"):
            if identity in output:
                raise ValueError("The hotspot profile must be an owner-only regular file")
    except (subprocess.SubprocessError, FileNotFoundError, OSError):
        pass


def hotspot_network(ssid=None, *, profile=None):
    if profile is None:
        profile = Path.home() / ".config" / "esp-brain" / "hotspot.json"
    try:
        open_flags = os.O_RDONLY
        if hasattr(os, "O_NOFOLLOW"):
            open_flags |= os.O_NOFOLLOW
        if hasattr(os, "O_NONBLOCK"):
            open_flags |= os.O_NONBLOCK
        fd = os.open(profile, open_flags)
    except FileNotFoundError:
        name = DEFAULT_SSID if ssid is None else ssid
        try:
            password = read_secret(f"Wi-Fi passphrase for {name!r}: ")
        except ValueError:
            raise ValueError("Set the hotspot passphrase in a private local terminal") from None
        validate_network(name, password)
        profile.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=profile.parent) as output:
            json.dump({"ssid": name, "password": password}, output)
            output.flush()
            try:
                os.link(output.name, profile)
            except FileExistsError:
                return hotspot_network(ssid, profile=profile)
        return name, password

    with os.fdopen(fd, encoding="utf-8") as saved:
        metadata = os.fstat(saved.fileno())
        if not stat.S_ISREG(metadata.st_mode):
            raise ValueError("The hotspot profile must be an owner-only regular file")
        if platform.system() == "Windows":
            _validate_windows_private(profile)
        else:
            if metadata.st_uid != os.getuid():
                raise ValueError("The hotspot profile must be an owner-only regular file")
            if metadata.st_mode & 0o077:
                raise ValueError("The hotspot profile must be an owner-only regular file")
        try:
            network = json.load(saved)
        except ValueError:
            raise ValueError("The private hotspot profile is invalid") from None
    if not isinstance(network, dict):
        raise ValueError("The private hotspot profile is invalid")
    name, password = validate_network(network.get("ssid"), network.get("password"))
    if ssid is not None and ssid != name:
        raise ValueError("The requested Wi-Fi name differs from the saved hotspot profile")
    return name, password


def connect(port):
    # Acquire cross-process UART lock (same mechanism as mcp_usb_server.py)
    lock_fd = None
    try:
        lock_fd = portalocker.Lock(
            UART_LOCK_PATH, mode="w",
            flags=os.O_CREAT | os.O_RDWR, timeout=0,
        )
    except (IOError, OSError, portalocker.LockException):
        raise RuntimeError("Another process holds the UART lock")

    connection = serial.Serial(baudrate=115200, timeout=0.25, write_timeout=3)
    connection.port = port
    connection.dtr = connection.rts = False
    connection.open()
    # Store lock for release by the caller
    connection._uart_lock = lock_fd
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


def start(connection, ssid, password, certificate, key, *, peer_audit=False, persist=False):
    frame = bytearray(json.dumps({
        "ssid": ssid, "password": password, "certificate": certificate, "key": key,
        "peer_audit": peer_audit,
    }, separators=(",", ":")).encode())
    try:
        if len(frame) > 4096:
            raise ValueError("Provisioning frame exceeds 4096 bytes. Use a compact EC certificate and key.")
        connection.reset_input_buffer()
        command = "link-store" if persist else "link-start"
        connection.write(f"{command} {len(frame)}\n".encode())
        expect(connection, f"BODY {len(frame)}".encode())
        connection.write(frame)
        expect(connection, b"LINK profile saved" if persist else b"LINK active https://192.168.4.1/")
    finally:
        frame[:] = bytes(len(frame))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    operation = parser.add_mutually_exclusive_group()
    operation.add_argument("--stop", action="store_true", help="Stop until the next boot or resume")
    operation.add_argument("--persist", action="store_true", help="Start and save to encrypted device storage")
    operation.add_argument("--resume", action="store_true", help="Start the saved device profile")
    operation.add_argument("--forget", action="store_true", help="Remove the saved device profile and stop")
    parser.add_argument("--ssid", help=f"Wi-Fi name when creating the private profile (default: {DEFAULT_SSID})")
    parser.add_argument("--certificate", type=Path)
    parser.add_argument("--key", type=Path)
    args = parser.parse_args()
    starting = not (args.stop or args.resume or args.forget)
    if starting and not (args.certificate and args.key):
        parser.error("Supply certificate and private-key files for start")
    if starting:
        try:
            ssid, password = hotspot_network(args.ssid)
        except (OSError, ValueError) as error:
            parser.error(str(error))
    connection = connect(args.port)
    try:
        if args.stop:
            connection.write(b"link-stop\n")
            expect(connection, b"LINK inactive")
            print("Hotspot stopped")
        elif args.forget:
            connection.write(b"link-forget\n")
            expect(connection, b"LINK profile cleared")
            print("Saved device hotspot profile removed")
        elif args.resume:
            connection.write(b"link-resume\n")
            expect(connection, b"LINK active https://192.168.4.1/")
            print("Saved hotspot started at https://192.168.4.1/")
        else:
            start(connection, ssid, password, args.certificate.read_text(), args.key.read_text(),
                  persist=args.persist)
            print("Hotspot started at https://192.168.4.1/")
            if args.persist:
                print("Saved the hotspot profile for automatic startup")
    finally:
        try:
            connection.close()
        except Exception:
            pass
        # Release cross-process UART lock
        lock_fd = getattr(connection, "_uart_lock", None)
        if lock_fd is not None:
            try:
                lock_fd.__exit__(None, None, None)
            except Exception:
                pass


if __name__ == "__main__":
    main()
