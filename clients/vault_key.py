"""Generate an independent vault recovery key or unlock the ESP32 over owner UART."""

import argparse
import os
import secrets
from pathlib import Path

if __package__:
    from .hotspot import connect, expect
    from .snapshot import open_exclusive, open_vault_key
else:
    from hotspot import connect, expect
    from snapshot import open_exclusive, open_vault_key


def unlock(port, key):
    port.write(b"vault-unlock\n")
    expect(port, b"BODY 32")
    port.write(key)
    expect(port, b"VAULT unlocked")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("key_file", type=Path)
    parser.add_argument("--port", help="Unlock a mounted encrypted vault via this owner UART")
    args = parser.parse_args()
    try:
        if args.port:
            with connect(args.port) as port:
                unlock(port, open_vault_key(args.key_file))
            print("Encrypted vault unlocked until eject or restart")
        else:
            handle = open_exclusive(args.key_file)
            try:
                with handle:
                    handle.write(secrets.token_bytes(32))
                    handle.flush()
                    os.fsync(handle.fileno())
            except OSError:
                args.key_file.unlink(missing_ok=True)
                raise
            print("Vault key created. Keep a protected copy separate from the USB drive.")
    except (ValueError, OSError, RuntimeError) as error:
        parser.exit(1, f"Vault key operation failed: {error}\n")


if __name__ == "__main__":
    main()
