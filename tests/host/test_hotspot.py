"""Exercise private Wi-Fi profile creation and reuse."""

import getpass
import os
import platform
import stat
import subprocess
import tempfile
import unittest
import warnings
from pathlib import Path
from unittest.mock import Mock, patch

from clients import hotspot


def _set_windows_private(filepath: Path) -> None:
    """Restrict file access to the current user only on Windows."""
    if platform.system() != "Windows":
        return
    username = os.environ.get("USERNAME", "")
    if not username:
        return
    subprocess.run(["icacls", str(filepath), "/inheritance:r"], capture_output=True, check=False)
    if username:
        subprocess.run(
            ["icacls", str(filepath), "/grant", f"{username}:F"],
            capture_output=True, check=False,
        )


class HotspotProfileTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.profile = Path(temporary.name) / "private" / "hotspot.json"

    def test_reuses_selected_network_and_password(self):
        with patch.object(getpass, "getpass", return_value="test passphrase") as prompt:
            expected = ("Existing ESP Brain", "test passphrase")
            self.assertEqual(hotspot.hotspot_network(expected[0], profile=self.profile), expected)
            _set_windows_private(self.profile)
            self.assertEqual(hotspot.hotspot_network(profile=self.profile), expected)
            with self.assertRaisesRegex(ValueError, "differs"):
                hotspot.hotspot_network("Different network", profile=self.profile)
            prompt.assert_called_once()
        if platform.system() != "Windows":
            self.assertEqual(stat.S_IMODE(self.profile.stat().st_mode), 0o600)
            self.assertEqual(stat.S_IMODE(self.profile.parent.stat().st_mode), 0o700)

    def test_rejects_insecure_profile_permissions(self):
        with patch.object(getpass, "getpass", return_value="test passphrase") as prompt:
            self.assertEqual(hotspot.hotspot_network(profile=self.profile)[0], "ESP Brain")
            if platform.system() == "Windows":
                subprocess.run(
                    ["icacls", str(self.profile), "/grant", "Everyone:R"],
                    capture_output=True, check=False,
                )
            else:
                self.profile.chmod(0o644)
            with self.assertRaisesRegex(ValueError, "owner-only"):
                hotspot.hotspot_network(profile=self.profile)
            prompt.assert_called_once()

    def test_requires_private_terminal_and_valid_credentials(self):
        with patch.object(getpass, "getpass", side_effect=lambda _: warnings.warn("echo", getpass.GetPassWarning)):
            with self.assertRaisesRegex(ValueError, "private local terminal"):
                hotspot.hotspot_network(profile=self.profile)
        with patch.object(getpass, "getpass", return_value="too short"):
            with self.assertRaisesRegex(ValueError, "12–63"):
                hotspot.hotspot_network(profile=self.profile)
        self.assertFalse(self.profile.exists())

    def test_uart_start_distinguishes_temporary_and_persistent_profiles(self):
        for persist, command, marker in (
            (False, b"link-start ", b"LINK active https://192.168.4.1/"),
            (True, b"link-store ", b"LINK profile saved"),
        ):
            with self.subTest(persist=persist), patch.object(hotspot, "expect") as expect:
                uart = Mock()
                frames = []
                uart.write.side_effect = lambda frame: frames.append(bytes(frame))
                hotspot.start(uart, "Example", "test passphrase", "certificate", "private key", persist=persist)
                self.assertEqual(frames[0], command + str(len(frames[1])).encode() + b"\n")
                expect.assert_called_with(uart, marker)
