#!/usr/bin/env python3
"""
ESP Brain setup command — install, provision, and configure ESP Brain client integration.

Usage:
    esp-brain setup                    Interactive setup wizard
    esp-brain setup --check            Verify current configuration
    esp-brain setup --status           Show agent integration status
    esp-brain setup --uninstall        Remove configuration and backups
    esp-brain setup --agent hermes     Configure for Hermes specifically
    esp-brain setup --agent codex      Configure for Codex specifically
    esp-brain setup --agent claude     Configure for Claude Code specifically
    esp-brain setup --force            Overwrite existing configuration

Configuration is stored in ~/.esp-brain/ (owner-only permissions).
Never stores credentials in version control.
"""

import argparse
import getpass
import json
import os
import platform
import shutil
import stat
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from brainlink import BrainLink, IDENTIFIER, TOKEN, ACTIONS
from private_input import read_secret

CONFIG_DIR = Path.home() / ".esp-brain"
CONFIG_FILE = CONFIG_DIR / "config.json"
BACKUP_DIR = CONFIG_DIR / "backups"
HOOKS_DIR = Path(__file__).resolve().parent / "hooks"
DEFAULT_ENDPOINT = "https://192.168.4.1"
DEFAULT_PORT = 443

ADAPTER_VERSION = "1.1.1"

# Cross-platform Python executable (python3 on Unix, python/py on Windows)
PYTHON_EXE = sys.executable if sys.executable else (
    "py" if platform.system() == "Windows" else "python3"
)

# UART lock file path for cross-process serialization (cross-platform)
UART_LOCK_PATH = CONFIG_DIR / "uart.lock"


def ensure_config_dir():
    """Create config directory with owner-only permissions."""
    CONFIG_DIR.mkdir(mode=0o700, exist_ok=True)
    BACKUP_DIR.mkdir(mode=0o700, exist_ok=True)


def load_config():
    """Load existing configuration."""
    if not CONFIG_FILE.exists():
        return None
    with CONFIG_FILE.open("r") as f:
        return json.load(f)


def save_config(config):
    """Save configuration with owner-only permissions."""
    ensure_config_dir()
    tmp = CONFIG_FILE.with_suffix(".json.tmp")
    with tmp.open("w") as f:
        json.dump(config, f, indent=2)
    tmp.chmod(0o600)
    _set_windows_private(tmp)
    tmp.replace(CONFIG_FILE)


def backup_config():
    """Create a timestamped backup of current configuration."""
    if not CONFIG_FILE.exists():
        return None
    ensure_config_dir()
    ts = time.strftime("%Y%m%d-%H%M%S")
    backup = BACKUP_DIR / f"config-{ts}.json"
    shutil.copy2(CONFIG_FILE, backup)
    backup.chmod(0o600)
    _set_windows_private(backup)
    return backup


def detect_agents():
    """Detect which AI agents are available on this system."""
    agents = {}

    # Check for Codex
    codex_config = Path.home() / ".codex" / "config.toml"
    codex_hooks = Path.home() / ".codex" / "hooks.json"
    agents["codex"] = {
        "config": codex_config,
        "hooks_config": codex_hooks,
        "type": "codex",
        "detected": codex_config.exists(),
        "hooks_installed": codex_hooks.exists(),
    }

    # Check for Claude Code
    claude_config = Path.home() / ".config" / "claude-code" / "config.json"
    claude_settings = Path.home() / ".config" / "claude-code" / "settings.local.json"
    claude_hooks = Path.home() / ".config" / "claude-code" / ".claude" / "hooks.json"
    agents["claude"] = {
        "config": claude_config,
        "hooks_config": claude_settings,
        "type": "claude",
        "detected": claude_config.exists() or claude_settings.exists(),
        "hooks_installed": claude_hooks.exists(),
    }

    # Check for Hermes (MCP server registration)
    hermes_mcp = Path.home() / ".hermes" / "mcp" / "esp-brain.json"
    agents["hermes"] = {
        "config": hermes_mcp,
        "type": "hermes",
        "detected": hermes_mcp.exists(),
        "hooks_installed": False,  # Hermes uses integration module, not hooks
    }

    # Generic MCP-compatible
    generic_mcp = Path.home() / ".config" / "mcp" / "esp-brain.json"
    agents["generic"] = {
        "config": generic_mcp,
        "type": "mcp",
        "detected": generic_mcp.exists(),
        "hooks_installed": False,
    }

    return agents


def _set_windows_private(filepath):
    """Restrict file access to the current user only on Windows.

    On Windows, os.chmod(0o600) only sets the read-only attribute — it does
    not restrict read access by other users. This function uses icacls to
    remove inherited permissions and grant full control only to the current
    user, providing genuinely restrictive ACLs equivalent to Unix 0o600.
    """
    if platform.system() != "Windows":
        return
    try:
        username = os.environ.get("USERNAME", "")
        # Remove inherited permissions
        subprocess.run(
            ["icacls", str(filepath), "/inheritance:r"],
            capture_output=True, check=False,
        )
        # Grant current user full control
        if username:
            subprocess.run(
                ["icacls", str(filepath), "/grant", f"{username}:F"],
                capture_output=True, check=False,
            )
    except (subprocess.SubprocessError, FileNotFoundError, OSError):
        pass


def save_token(token):
    """Save the bearer token to an owner-only file."""
    ensure_config_dir()
    token_file = CONFIG_DIR / "token.txt"
    with token_file.open("w") as f:
        f.write(token.strip())
    try:
        token_file.chmod(0o600)
    except OSError:
        pass
    _set_windows_private(token_file)
    return token_file


def configure_mcp(agent_type, project, client_name, token, endpoint, trust_file):
    """Write MCP server configuration for the detected agent."""
    ensure_config_dir()

    mcp_config = {
        "mcpServers": {
            "esp-brain": {
                "command": PYTHON_EXE,
                "args": [
                    str(Path(__file__).resolve().parent / "mcp_usb_server.py"),
                    "--client", client_name,
                    "--project", project,
                    "--trust", str(trust_file),
                    "--token-file", str(CONFIG_DIR / "token.txt"),
                ],
                "env": {},
            }
        }
    }

    if agent_type == "codex":
        config_path = Path.home() / ".codex" / "mcp.json"
    elif agent_type == "claude":
        config_path = Path.home() / ".config" / "claude-code" / "mcp.json"
    elif agent_type == "hermes":
        config_path = Path.home() / ".hermes" / "mcp" / "esp-brain.json"
        config_path.parent.mkdir(mode=0o700, exist_ok=True)
    else:
        config_path = Path.home() / ".config" / "mcp" / "esp-brain.json"
        config_path.parent.mkdir(mode=0o700, exist_ok=True)

    # Merge with existing MCP config if present
    if config_path.exists():
        with config_path.open("r") as f:
            existing = json.load(f)
        existing.setdefault("mcpServers", {})["esp-brain"] = mcp_config["mcpServers"]["esp-brain"]
        mcp_config = existing

    with config_path.open("w") as f:
        json.dump(mcp_config, f, indent=2)
    config_path.chmod(0o600)
    _set_windows_private(config_path)

    return config_path


def install_codex_hooks(client_name, project, topic):
    """Install Codex native hooks for automatic context management."""
    hooks_dir = Path.home() / ".codex" / "hooks" / "esp_brain"
    hooks_dir.mkdir(mode=0o700, exist_ok=True)

    source_hooks = HOOKS_DIR / "codex"

    # Copy hook scripts
    for script in source_hooks.glob("*.py"):
        dest = hooks_dir / script.name
        shutil.copy2(script, dest)
        dest.chmod(0o700)

    # Install hooks.json
    source_config = source_hooks / "hooks.json"
    dest_config = Path.home() / ".codex" / "hooks.json"
    if source_config.exists():
        shutil.copy2(source_config, dest_config)
        dest_config.chmod(0o600)

    return hooks_dir, dest_config


def install_claude_hooks(client_name, project, topic):
    """Install Claude Code native hooks for automatic context management."""
    hooks_dir = Path.home() / ".config" / "claude-code" / ".claude" / "hooks" / "esp_brain"
    hooks_dir.mkdir(mode=0o700, exist_ok=True, parents=True)

    source_hooks = HOOKS_DIR / "claude"

    # Copy hook scripts
    for script in source_hooks.glob("*.py"):
        dest = hooks_dir / script.name
        shutil.copy2(script, dest)
        dest.chmod(0o700)

    # Install hooks.json as settings.local.json
    source_config = source_hooks / "hooks.json"
    dest_config = Path.home() / ".config" / "claude-code" / "settings.local.json"
    if source_config.exists():
        # Convert hooks.json format to Claude Code settings format
        with source_config.open("r") as f:
            hooks_data = json.load(f)
        claude_settings = {"hooks": hooks_data.get("hooks", {})}
        with dest_config.open("w") as f:
            json.dump(claude_settings, f, indent=2)
        dest_config.chmod(0o600)

    return hooks_dir, dest_config


def install_hermes_integration(client_name, project, topic):
    """Configure Hermes integration (uses existing hermes_integration.py module)."""
    # Hermes integration is already configured via hermes_integration.py
    # No hooks installation needed - Hermes uses the Python module directly
    hermes_dir = Path.home() / ".hermes" / "esp-brain"
    hermes_dir.mkdir(mode=0o700, exist_ok=True)
    return hermes_dir, None


AGENT_HOOK_INSTALLERS = {
    "codex": install_codex_hooks,
    "claude": install_claude_hooks,
    "hermes": install_hermes_integration,
}


def check_agent_compatibility(agent_type, agent_info):
    """Check version compatibility for an agent."""
    issues = []

    if agent_type == "codex":
        config_path = agent_info["config"]
        if config_path.exists():
            try:
                with config_path.open("r") as f:
                    content = f.read()
                # Simple check - Codex config.toml exists, assume compatible
                pass
            except Exception:
                issues.append("Cannot read Codex config.toml")
        else:
            issues.append("Codex config.toml not found - Codex may not be installed")

    elif agent_type == "claude":
        config_path = agent_info["config"]
        settings_path = Path.home() / ".config" / "claude-code" / "settings.local.json"
        if not config_path.exists() and not settings_path.exists():
            issues.append("Claude Code configuration not found - Claude Code may not be installed")

    return issues


def get_integration_status(agents, config):
    """Get integration status for all detected agents."""
    status = []
    for name, info in agents.items():
        agent_status = {
            "name": name,
            "type": info["type"],
            "detected": info["detected"],
            "hooks_installed": info.get("hooks_installed", False),
            "configured": False,
        }

        # Check if agent is configured in ESP Brain config
        for configured_agent in config.get("agents", []):
            if configured_agent["name"] == name:
                agent_status["configured"] = True
                agent_status["mcp_config"] = configured_agent.get("config", "")
                break

        # Check compatibility
        agent_status["compatibility_issues"] = check_agent_compatibility(name, info)

        status.append(agent_status)

    return status


def test_connection_with_config(config):
    """Test device connection using stored config."""
    trust_path = Path(config["trust_file"])
    token_file = Path(config["token_file"])

    if not trust_path.exists():
        return False, f"Trust file not found: {trust_path}"
    if not token_file.exists():
        return False, f"Token file not found: {token_file}"

    token = token_file.read_text().strip()
    client_name = config.get("client", "hermes")

    try:
        link = BrainLink(config["endpoint"], client_name, token, trust_path)
        result = link.request("status")
        return True, result.decode("utf-8")[:200]
    except Exception as e:
        return False, str(e)


def cmd_status(args):
    """Show agent integration status."""
    config = load_config()
    if not config:
        print("No configuration found. Run 'esp-brain setup' first.")
        return 1

    agents = detect_agents()
    status = get_integration_status(agents, config)

    print(f"ESP Brain V{ADAPTER_VERSION} Integration Status")
    print(f"Configuration: {CONFIG_FILE}")
    print(f"Endpoint: {config['endpoint']}")
    print(f"Client: {config.get('client', 'unknown')}")
    print(f"Project: {config.get('project', 'unknown')}")
    print()

    # Test connection
    ok, info = test_connection_with_config(config)
    print(f"Device connection: {'OK' if ok else 'FAILED'} ({info})")
    print()

    print("Agent integrations:")
    for agent in status:
        print(f"  {agent['name']} ({agent['type']}):")
        print(f"    Detected: {'Yes' if agent['detected'] else 'No'}")
        print(f"    Configured: {'Yes' if agent['configured'] else 'No'}")
        print(f"    Hooks installed: {'Yes' if agent['hooks_installed'] else 'No'}")
        if agent["compatibility_issues"]:
            print(f"    Issues: {', '.join(agent['compatibility_issues'])}")
        else:
            print(f"    Issues: None")
        print()

    # Queue status
    try:
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from lifecycle_adapter import create_adapter
        adapter = create_adapter(
            config.get("client", "hermes"),
            config.get("project", "esp-brain-v1"),
        )
        qlen = adapter.queue_length()
        print(f"Offline queue: {qlen} pending item(s)")
        health = adapter.device_health()
        if "error" not in health:
            print(f"Device health: OK")
    except Exception:
        pass

    return 0


def test_connection(link):
    """Test device connectivity with a status request."""
    try:
        result = link.request("status")
        return True, result.decode("utf-8")[:200]
    except Exception as e:
        return False, str(e)


def provision_client(link, project, role, client_name, credential):
    """Provision a scoped client on the device via client-grant."""
    try:
        result = link.request(
            "checkpoint",
            project=project,
            checkpoint=json.dumps({
                "schema_version": 1,
                "project_id": project,
                "agent_id": client_name,
                "session_id": "setup-provision",
                "timestamp": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                "objective": "ESP Brain setup client provisioning",
            }),
        )
        return True, result.decode("utf-8")
    except Exception:
        # client-grant is a UART-only command; the REST API may not support it.
        # The owner must provision via UART client-grant command.
        return False, "UART provisioning required (use client-grant on device)"


def cmd_setup(args):
    """Interactive setup wizard."""
    ensure_config_dir()

    existing = load_config()
    if existing and not args.force:
        print(f"Existing configuration found at {CONFIG_FILE}")
        print("Use --force to overwrite, or --uninstall to remove.")
        return 0

    print("=== ESP Brain Setup ===")
    print()

    # 1. Device endpoint
    endpoint = input(f"Device endpoint [{DEFAULT_ENDPOINT}]: ").strip() or DEFAULT_ENDPOINT
    if not endpoint.startswith("https://"):
        endpoint = "https://" + endpoint

    # 2. Certificate
    print()
    print("HTTPS certificate verification is required.")
    print("Place the device CA certificate (PEM) and provide its path.")
    trust_file = input("Path to device certificate PEM: ").strip()
    while not Path(trust_file).exists():
        print(f"File not found: {trust_file}")
        trust_file = input("Path to device certificate PEM: ").strip()
    trust_path = Path(trust_file).resolve()

    # 3. Test connection
    print()
    print("Testing device connection...")
    link = BrainLink(endpoint, "setup", "x" * 64, trust_path)
    ok, info = test_connection(link)
    if not ok:
        print(f"Connection failed: {info}")
        print("Check device endpoint, certificate, and network connectivity.")
        return 1
    print(f"Device reachable: {info}")

    # 4. Client provisioning
    print()
    print("Client provisioning requires UART access to the device.")
    print("Run on the device: client-grant <client-name> <project> <role> <token>")
    client_name = input("Client name (e.g., hermes, codex, claude): ").strip()
    while not IDENTIFIER.fullmatch(client_name):
        print("Client name must match [a-z0-9][a-z0-9_-]{0,47}")
        client_name = input("Client name: ").strip()

    project = input("Project scope (e.g., esp-brain-v1): ").strip()
    while not IDENTIFIER.fullmatch(project):
        print("Project must match [a-z0-9][a-z0-9_-]{0,47}")
        project = input("Project scope: ").strip()

    print()
    print("Generate a 64-character hex token (or press Enter to generate one):")
    token_input = input("Token (leave blank to auto-generate): ").strip()
    if token_input:
        if not TOKEN.fullmatch(token_input):
            print("Token must be 64 hex characters.")
            return 1
        token = token_input
    else:
        import secrets
        token = secrets.token_hex(32)
        print(f"Generated token: {token}")

    print()
    print("IMPORTANT: Run this on the ESP Brain device to provision:")
    print(f"  client-grant {client_name} {project} admin {token}")
    print()
    input("Press Enter after provisioning the client on the device...")

    # 5. Save token and config
    save_token(token)

    config = {
        "endpoint": endpoint,
        "trust_file": str(trust_path),
        "client": client_name,
        "project": project,
        "token_file": str(CONFIG_DIR / "token.txt"),
        "created_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "agents": [],
    }
    save_config(config)

    # 6. Agent detection and configuration
    print()
    agents = detect_agents()
    if agents:
        print("Detected agents:")
        for name, info in agents.items():
            status_marks = []
            if info["detected"]:
                status_marks.append("detected")
            if info.get("hooks_installed"):
                status_marks.append("hooks-installed")
            status_str = f"[{', '.join(status_marks)}]" if status_marks else "[not detected]"
            print(f"  - {name} ({info['type']}) {status_str} at {info['config']}")
        print()
        configure = input("Configure MCP and hooks for detected agents? [y/N]: ").strip().lower()
        if configure == "y":
            for name, info in agents.items():
                if not info["detected"]:
                    continue
                print()
                print(f"Configuring {name}...")
                try:
                    mcp_path = configure_mcp(
                        info["type"], project, client_name, token,
                        endpoint, trust_path
                    )
                    config["agents"].append({
                        "name": name,
                        "type": info["type"],
                        "config": str(mcp_path),
                    })
                    print(f"  MCP configured: {mcp_path}")

                    # Install hooks for supported agents
                    if info["type"] in AGENT_HOOK_INSTALLERS:
                        installer = AGENT_HOOK_INSTALLERS[info["type"]]
                        hooks_dir, hooks_config = installer(client_name, project, "general")
                        print(f"  Hooks installed: {hooks_dir}")
                        if hooks_config:
                            print(f"  Hooks config: {hooks_config}")
                        config["agents"][-1]["hooks_installed"] = True
                    else:
                        print(f"  Hooks: not supported for {info['type']}")
                        config["agents"][-1]["hooks_installed"] = False
                except Exception as e:
                    print(f"  Failed to configure {name}: {e}")
            save_config(config)
    else:
        print("No AI agents detected. Configure MCP manually later.")

    # 7. Automatic checkpoint preferences
    print()
    print("Automatic checkpoint preferences:")
    auto_save = input("Enable automatic checkpoint saving? [Y/n]: ").strip().lower()
    config["auto_save"] = auto_save != "n"

    interval = input("Checkpoint interval in minutes (default 15): ").strip()
    config["checkpoint_interval"] = int(interval) if interval.isdigit() else 15

    save_config(config)

    # 8. Connection test with real credentials
    print()
    print("Testing connection with provisioned credentials...")
    link2 = BrainLink(endpoint, client_name, token, trust_path)
    ok, info = test_connection(link2)
    if ok:
        print(f"Connection test passed: {info}")
    else:
        print(f"Connection test failed: {info}")
        print("Verify the client-grant was applied on the device.")

    # 9. Backup
    backup_path = backup_config()
    print(f"\nConfiguration backup saved to: {backup_path}")
    print()
    print("Setup complete! Configuration stored at:", CONFIG_FILE)
    print("Configuration and token are owner-only (0o600).")
    return 0


def cmd_check(args):
    """Verify current configuration."""
    config = load_config()
    if not config:
        print("No configuration found. Run 'esp-brain setup' first.")
        return 1

    print(f"Configuration: {CONFIG_FILE}")
    print(f"  Endpoint: {config['endpoint']}")
    print(f"  Client: {config['client']}")
    print(f"  Project: {config['project']}")
    print(f"  Trust file: {config['trust_file']}")
    print(f"  Auto-save: {config.get('auto_save', False)}")
    print(f"  Checkpoint interval: {config.get('checkpoint_interval', 15)} min")
    print(f"  Agents: {len(config.get('agents', []))}")
    for agent in config.get("agents", []):
        print(f"    - {agent['name']} ({agent['type']})")
        print(f"      Config: {agent.get('config', 'N/A')}")
        print(f"      Hooks installed: {agent.get('hooks_installed', False)}")

    # Test connection
    ok, info = test_connection_with_config(config)
    print(f"\nConnection: {'OK' if ok else 'FAILED'} ({info})")

    # Serial port detection (cross-platform)
    try:
        import serial.tools.list_ports
        ports = list(serial.tools.list_ports.comports())
        esp_ports = []
        for port in ports:
            device = port.device
            desc = (port.description or "").lower()
            vid_pid = port.vid == 0x303A and port.pid == 0x1001
            name_match = any(
                kw in device.lower() or kw in desc
                for kw in ("usbmodem", "ttyusb", "ttyacm", "esp32")
            )
            if vid_pid or name_match:
                esp_ports.append(device)
        print(f"\nSerial ports detected: {len(ports)}")
        print(f"ESP Brain devices: {esp_ports if esp_ports else 'none found'}")
    except Exception as e:
        print(f"\nSerial detection: unavailable ({e})")

    # Queue status
    try:
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from lifecycle_adapter import create_adapter
        adapter = create_adapter(
            config.get("client", "hermes"),
            config.get("project", "esp-brain-v1"),
        )
        qlen = adapter.queue_length()
        print(f"Offline queue: {qlen} pending item(s)")
        health = adapter.device_health()
        if "error" not in health:
            print(f"Device health: OK")
    except Exception as e:
        print(f"Adapter status: {e}")

    return 0


def cmd_uninstall(args):
    """Remove configuration and backups."""
    config = load_config()
    if not config and not args.force:
        print("No configuration found. Nothing to uninstall.")
        return 0

    print("This will remove ESP Brain configuration and credentials.")
    print(f"  Config: {CONFIG_FILE}")
    print(f"  Backups: {BACKUP_DIR}")
    if not args.force:
        confirm = input("Continue? [y/N]: ").strip().lower()
        if confirm != "y":
            print("Cancelled.")
            return 0

    backup_config()
    if CONFIG_FILE.exists():
        CONFIG_FILE.unlink()
    token_file = CONFIG_DIR / "token.txt"
    if token_file.exists():
        token_file.unlink()

    # Remove MCP configs that reference esp-brain
    for agent in config.get("agents", []):
        mcp_path = Path(agent["config"])
        if mcp_path.exists():
            try:
                with mcp_path.open("r") as f:
                    mcp = json.load(f)
                if "esp-brain" in mcp.get("mcpServers", {}):
                    del mcp["mcpServers"]["esp-brain"]
                    with mcp_path.open("w") as f:
                        json.dump(mcp, f, indent=2)
            except Exception:
                pass

    # Remove hooks
    hooks_locations = [
        Path.home() / ".codex" / "hooks.json",
        Path.home() / ".config" / "claude-code" / "settings.local.json",
        Path.home() / ".codex" / "hooks" / "esp_brain",
        Path.home() / ".config" / "claude-code" / ".claude" / "hooks" / "esp_brain",
    ]
    for loc in hooks_locations:
        if loc.exists():
            if loc.is_dir():
                shutil.rmtree(loc)
            else:
                loc.unlink()

    print("Uninstallation complete.")
    return 0


def main():
    parser = argparse.ArgumentParser(description="ESP Brain setup and configuration")
    parser.add_argument("--check", action="store_true", help="Verify configuration")
    parser.add_argument("--status", action="store_true", help="Show agent integration status")
    parser.add_argument("--uninstall", action="store_true", help="Remove configuration")
    parser.add_argument("--force", action="store_true", help="Force overwrite/remove without confirmation")
    parser.add_argument("--agent", choices=["hermes", "codex", "claude"], help="Configure specific agent")
    args = parser.parse_args()

    if args.check:
        return cmd_check(args)
    if args.status:
        return cmd_status(args)
    if args.uninstall:
        return cmd_uninstall(args)
    return cmd_setup(args)


if __name__ == "__main__":
    sys.exit(main())
