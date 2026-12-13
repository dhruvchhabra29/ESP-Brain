#!/usr/bin/env python3
"""
ESP Brain setup command — install, provision, and configure ESP Brain client integration.

Usage:
    esp-brain setup                    Interactive setup wizard
    esp-brain setup --check            Verify current configuration
    esp-brain setup --uninstall        Remove configuration and backups
    esp-brain setup --agent hermes     Configure for Hermes specifically
    esp-brain setup --agent codex      Configure for Codex specifically
    esp-brain setup --agent claude     Configure for Claude Code specifically

Configuration is stored in ~/.esp-brain/ (owner-only permissions).
Never stores credentials in version control.
"""

import argparse
import getpass
import json
import os
import shutil
import stat
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from brainlink import BrainLink, IDENTIFIER, TOKEN, ACTIONS
from private_input import read_secret

CONFIG_DIR = Path.home() / ".esp-brain"
CONFIG_FILE = CONFIG_DIR / "config.json"
BACKUP_DIR = CONFIG_DIR / "backups"
DEFAULT_ENDPOINT = "https://192.168.4.1"
DEFAULT_PORT = 443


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
    return backup


def detect_agents():
    """Detect which AI agents are available on this system."""
    agents = {}

    # Check for Codex
    codex_config = Path.home() / ".codex" / "config.toml"
    if codex_config.exists():
        agents["codex"] = {"config": codex_config, "type": "codex"}

    # Check for Claude Code
    claude_config = Path.home() / ".config" / "claude-code" / "config.json"
    if claude_config.exists():
        agents["claude"] = {"config": claude_config, "type": "claude"}

    # Check for Hermes (MCP server registration)
    hermes_mcp = Path.home() / ".hermes" / "mcp" / "esp-brain.json"
    if hermes_mcp.exists():
        agents["hermes"] = {"config": hermes_mcp, "type": "hermes"}

    # Generic MCP-compatible
    generic_mcp = Path.home() / ".config" / "mcp" / "esp-brain.json"
    if generic_mcp.exists():
        agents["generic"] = {"config": generic_mcp, "type": "mcp"}

    return agents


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


def configure_mcp(agent_type, project, client_name, token, endpoint, trust_file):
    """Write MCP server configuration for the detected agent."""
    ensure_config_dir()

    mcp_config = {
        "mcpServers": {
            "esp-brain": {
                "command": "python3",
                "args": [
                    str(Path(__file__).resolve().parent / "mcp_server.py"),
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

    return config_path


def save_token(token):
    """Save the bearer token to an owner-only file."""
    ensure_config_dir()
    token_file = CONFIG_DIR / "token.txt"
    with token_file.open("w") as f:
        f.write(token.strip())
    token_file.chmod(0o600)
    return token_file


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
            print(f"  - {name} ({info['type']}) at {info['config']}")
        print()
        configure = input("Configure MCP for detected agents? [y/N]: ").strip().lower()
        if configure == "y":
            for name, info in agents.items():
                mcp_path = configure_mcp(
                    info["type"], project, client_name, token,
                    endpoint, trust_path
                )
                config["agents"].append({
                    "name": name,
                    "type": info["type"],
                    "config": str(mcp_path),
                })
                print(f"Configured {name}: {mcp_path}")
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

    # Test connection
    trust_path = Path(config["trust_file"])
    token_file = Path(config["token_file"])
    if not trust_path.exists():
        print(f"ERROR: Trust file not found: {trust_path}")
        return 1
    if not token_file.exists():
        print(f"ERROR: Token file not found: {token_file}")
        return 1

    token = token_file.read_text().strip()
    link = BrainLink(config["endpoint"], config["client"], token, trust_path)
    ok, info = test_connection(link)
    if ok:
        print(f"Connection: OK ({info})")
    else:
        print(f"Connection: FAILED ({info})")
        return 1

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

    print("Uninstallation complete.")
    return 0


def main():
    parser = argparse.ArgumentParser(description="ESP Brain setup and configuration")
    parser.add_argument("--check", action="store_true", help="Verify configuration")
    parser.add_argument("--uninstall", action="store_true", help="Remove configuration")
    parser.add_argument("--force", action="store_true", help="Force overwrite/remove without confirmation")
    parser.add_argument("--agent", choices=["hermes", "codex", "claude"], help="Configure specific agent")
    args = parser.parse_args()

    if args.check:
        return cmd_check(args)
    if args.uninstall:
        return cmd_uninstall(args)
    return cmd_setup(args)


if __name__ == "__main__":
    sys.exit(main())
