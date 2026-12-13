#!/usr/bin/env python3
"""
ESP Brain V1.1.1 — Cross-Platform Agent-Native Setup and Installation

Universal entry point for installing and configuring ESP Brain as an
agent-accessible hardware memory appliance across Windows, macOS and Linux.

Usage:
    python3 setup.py                 Interactive setup wizard
    python3 setup.py --doctor        Self-diagnostics (PASS/FAIL/BLOCKED/NOT APPLICABLE)
    python3 setup.py --status        Show current integration status
    python3 setup.py --repair        Repair known configuration problems
    python3 setup.py --uninstall     Remove configuration and hooks
    python3 setup.py --json          Structured JSON output (machine-readable)

When invoked by an AI agent, this installer:
  - Detects the operating system, Python version, and installed AI agents
  - Verifies ESP Brain hardware connectivity and firmware compatibility
  - Provisions scoped credentials for each selected agent via UART client-grant
  - Installs native lifecycle hooks for automatic context management
  - Registers the USB MCP server with each agent
  - Verifies all five MCP tools (context, search, restore, save, contribute)
  - Runs physical acceptance tests (save/restore round-trip)

Never modifies firmware without explicit approval.
Never stores credentials in version control or logs.
Never erases or formats the user's USB drive.
Preserves existing configurations and unrelated agent settings.
Works on Windows 10, Windows 11, macOS (Apple Silicon and Intel),
and Linux x64 / ARM64 without WSL, Docker or virtual machines.
"""

import argparse
import hashlib
import json
import os
import platform
import shutil
import stat
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "clients"))

from setup import (
    CONFIG_DIR, CONFIG_FILE, BACKUP_DIR, ADAPTER_VERSION,
    detect_agents, save_config, load_config, backup_config,
    save_token, configure_mcp, install_codex_hooks,
    install_claude_hooks, install_hermes_integration,
    AGENT_HOOK_INSTALLERS, get_integration_status,
    test_connection_with_config, cmd_check as setup_cmd_check,
    IDENTIFIER, TOKEN,
)
from brainlink import BrainLink

HOOKS_DIR = Path(__file__).resolve().parent / "clients" / "hooks"
REPO_ROOT = Path(__file__).resolve().parent

SUPPORTED_AGENTS = ("codex", "claude", "hermes")
MIN_PYTHON = (3, 8)

# Cross-platform lock file for serial transaction serialization
UART_LOCK_PATH = Path.home() / ".esp-brain" / "uart.lock"

# ════════════════════════════════════════════════════════════════════════════
# System diagnostics
# ════════════════════════════════════════════════════════════════════════════

def detect_platform():
    """Detect operating system, architecture and Python version.

    Returns dict with:
      system: 'Windows', 'Darwin' (macOS), 'Linux'
      python_major/minor/patch: version components
      architecture: 'x64', 'ARM64', etc.
      is_windows, is_macos, is_linux: booleans
    """
    system = platform.system()
    py = platform.python_version_tuple()
    arch = platform.machine()
    return {
        "system": system,
        "is_windows": system == "Windows",
        "is_macos": system == "Darwin",
        "is_linux": system == "Linux",
        "python_major": int(py[0]),
        "python_minor": int(py[1]),
        "python_patch": int(py[2]),
        "architecture": arch,
    }


def check_python_version():
    """Check Python meets minimum version."""
    plat = detect_platform()
    major, minor = plat["python_major"], plat["python_minor"]
    if (major, minor) < MIN_PYTHON:
        return False, f"Python {major}.{minor} < minimum {MIN_PYTHON[0]}.{MIN_PYTHON[1]}"
    return True, f"Python {major}.{minor}.{plat['python_patch']}"


def check_serial_interfaces():
    """List available serial interfaces using serial.tools.list_ports.

    Cross-platform: supports Windows COM ports (including COM ports above COM9),
    macOS /dev/cu.usbmodem*, Linux /dev/ttyUSB* and /dev/ttyACM*.

    Does NOT assume missing hardware based on OS-specific mounted volumes.
    """
    import serial.tools.list_ports
    candidates = []
    try:
        for port in serial.tools.list_ports.comports():
            candidates.append(port.device)
    except Exception:
        pass
    return sorted(candidates)


def check_esp32_connected(serial_ports):
    """Check if an ESP Brain device appears connected.

    Detection strategy:
    1. Try VID/PID matching (most reliable for ESP32-S3)
    2. Fall back to name matching (usbmodem, ttyUSB, ttyACM, COM*)

    Never selects an arbitrary serial device.
    """
    import serial.tools.list_ports
    esp_ports = []

    try:
        ports = serial.tools.list_ports.comports()
        for port in ports:
            device = port.device
            vid_pid_match = (
                port.vid == 0x303A and port.pid == 0x1001
            )
            name_match = any(
                kw in device.lower() or kw in (port.description or "").lower()
                for kw in ("usbmodem", "ttyusb", "ttyacm", "esp32")
            )
            if vid_pid_match or name_match:
                esp_ports.append(device)
    except Exception:
        pass

    return len(esp_ports) > 0, esp_ports


def check_firmware_version(serial_port):
    """Attempt to read firmware version from connected device.

    This would require UART communication; for now return unknown.
    """
    return "unknown"


def check_dependencies():
    """Check required Python dependencies."""
    deps = {}
    for dep in ("pyserial",):
        try:
            __import__(dep)
            deps[dep] = True
        except ImportError:
            deps[dep] = False
    return deps


def check_agents_installed():
    """Check which AI agents are installed (cross-platform)."""
    agents = {}
    home = Path.home()

    # Codex: Windows and Unix use ~/.codex/config.toml
    codex_config = home / ".codex" / "config.toml"
    agents["codex"] = codex_config.exists()

    # Claude Code: ~/.config/claude-code/config.json or settings.local.json
    claude_config = home / ".config" / "claude-code" / "config.json"
    claude_settings = home / ".config" / "claude-code" / "settings.local.json"
    agents["claude"] = claude_config.exists() or claude_settings.exists()

    # Hermes: ~/.hermes/mcp/esp-brain.json
    hermes_mcp = home / ".hermes" / "mcp" / "esp-brain.json"
    agents["hermes"] = hermes_mcp.exists()

    return agents


def run_doctor():
    """Run full self-diagnostics. Returns dict of results."""
    results = {
        "adapter_version": ADAPTER_VERSION,
        "platform": None,
        "python": None,
        "serial_ports": None,
        "esp32_connected": None,
        "firmware_version": None,
        "dependencies": None,
        "agents": None,
        "config": None,
        "device_connection": None,
        "overall": "NOT APPLICABLE",
    }

    # Platform
    plat = detect_platform()
    results["platform"] = f"{plat['system']} {plat['architecture']}"
    results["python"] = f"{plat['python_major']}.{plat['python_minor']}.{plat['python_patch']}"

    # Python version check
    py_ok, py_msg = check_python_version()
    if not py_ok:
        results["overall"] = "FAIL"
        results["python_error"] = py_msg

    # Serial ports
    serial_ports = check_serial_interfaces()
    results["serial_ports"] = serial_ports if serial_ports else "none found"

    # ESP32 detection
    esp_ok, esp_ports = check_esp32_connected(serial_ports)
    results["esp32_connected"] = esp_ok
    if esp_ok:
        results["firmware_version"] = check_firmware_version(esp_ports[0])

    # Dependencies
    deps = check_dependencies()
    results["dependencies"] = deps
    if not all(deps.values()):
        missing = [k for k, v in deps.items() if not v]
        results["python_error"] = (results.get("python_error", "") + f"; missing: {missing}").strip("; ")

    # Agents
    agents = check_agents_installed()
    results["agents"] = {k: v for k, v in agents.items() if v}
    if not any(agents.values()):
        results["agents_note"] = "No supported AI agents detected"

    # Config
    config = load_config()
    results["config"] = config is not None
    if config:
        ok, info = test_connection_with_config(config)
        results["device_connection"] = {"ok": ok, "info": info}
        if not ok:
            results["overall"] = "BLOCKED"
            results["connection_error"] = info

    # Overall assessment
    if results["overall"] == "BLOCKED":
        pass
    elif not py_ok:
        results["overall"] = "FAIL"
    elif not config:
        results["overall"] = "NOT APPLICABLE"  # Not configured yet
    elif not esp_ok:
        results["overall"] = "NOT APPLICABLE"  # Hardware not connected
    else:
        results["overall"] = "PASS"

    return results


def format_doctor(results):
    """Format doctor results for human-readable output."""
    lines = []
    lines.append(f"ESP Brain V{results['adapter_version']} — Doctor Diagnostics")
    lines.append("=" * 60)
    lines.append(f"Platform: {results['platform']}")
    lines.append(f"Python: {results['python']}")
    if results.get("python_error"):
        lines.append(f"  ⚠ {results['python_error']}")
    lines.append(f"Serial ports: {results['serial_ports']}")
    lines.append(f"ESP32-S3 connected: {'Yes' if results['esp32_connected'] else 'No'}")
    if results["esp32_connected"]:
        lines.append(f"  Firmware version: {results['firmware_version']}")
    lines.append(f"Dependencies: {results['dependencies']}")
    lines.append(f"Agents detected: {results['agents'] or 'none'}")
    lines.append(f"ESP Brain configured: {'Yes' if results['config'] else 'No'}")
    if results.get("device_connection"):
        dc = results["device_connection"]
        lines.append(f"Device connection: {'OK' if dc['ok'] else 'FAILED'} ({dc['info']})")
    lines.append(f"\nOverall: {results['overall']}")
    return "\n".join(lines)


# ════════════════════════════════════════════════════════════════════════════
# Credential provisioning (cross-platform)
# ════════════════════════════════════════════════════════════════════════════

def compute_client_digest(token: str) -> str:
    """Compute SHA-256 digest of a token for client-grant provisioning."""
    return hashlib.sha256(token.encode("utf-8")).hexdigest()


def secure_write_token(token: str):
    """Write token to secure file with platform-appropriate permissions.

    On macOS/Linux: chmod 0o600 (owner read/write only).
    On Windows: file inherits default ACLs (user-only access typical).
    Never prints or logs the raw token.
    """
    CONFIG_DIR.mkdir(mode=0o700, exist_ok=True)
    token_path = CONFIG_DIR / "token.txt"
    token_path.write_text(token + "\n")
    try:
        token_path.chmod(0o600)
    except OSError:
        # On Windows, chmod has limited effect but file is still user-scoped
        pass
    return token_path


def provision_agent_credential(link, client_name, project, role="read-contribute"):
    """Provision credentials for an agent via UART client-grant.

    Generates a new token, computes its SHA-256 digest, and provisions
    it via the firmware's client-grant command over UART.

    Never prints or logs the raw token.
    """
    import secrets
    token = secrets.token_hex(32)
    digest = compute_client_digest(token)

    # Save token to secure file
    save_token(token)

    # Provision via firmware client-grant (UART only)
    try:
        result = link.request(
            "client-grant",
            project=project,
            client=client_name,
            role=role,
            digest=digest,
        )
        return True, token, result.decode("utf-8")[:200] if isinstance(result, bytes) else str(result)[:200]
    except Exception as e:
        return False, token, f"Provisioning failed: {e}"


# ════════════════════════════════════════════════════════════════════════════
# Project identity and isolation (cross-platform)
# ════════════════════════════════════════════════════════════════════════════

def detect_project_identity():
    """Detect current project identity from repository configuration.

    Uses git remote URL, directory name, and any existing ESP Brain
    project configuration to determine a stable project scope identifier.

    Project identity is repository-based (not path-dependent) so that
    the same project works across Windows and macOS paths.
    """
    repo_root = Path(__file__).resolve().parent.parent if "__file__" in dir() else Path.cwd()

    # Check for existing ESP Brain project config
    project_config = repo_root / ".esp-brain-project.json"
    if project_config.exists():
        try:
            with project_config.open("r") as f:
                data = json.load(f)
            return data.get("project_id", repo_root.name)
        except Exception:
            pass

    # Fall back to directory name (sanitized)
    project_name = repo_root.name
    sanitized = "".join(c if c.isalnum() or c in "-_" else "-" for c in project_name.lower())
    return sanitized[:48]


def save_project_identity(project_id, project_name=None, topic="general"):
    """Save project identity for cross-agent resolution."""
    CONFIG_DIR.mkdir(mode=0o700, exist_ok=True)
    project_file = CONFIG_DIR / "projects.json"
    projects = {}
    if project_file.exists():
        try:
            with project_file.open("r") as f:
                projects = json.load(f)
        except Exception:
            projects = {}

    projects[project_id] = {
        "name": project_name or project_id,
        "topic": topic,
        "configured_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
    }

    with project_file.open("w") as f:
        json.dump(projects, f, indent=2)
    try:
        project_file.chmod(0o600)
    except OSError:
        pass


def load_project_identity(project_id=None):
    """Load project identity."""
    CONFIG_DIR.mkdir(mode=0o700, exist_ok=True)
    project_file = CONFIG_DIR / "projects.json"
    if not project_file.exists():
        return None
    try:
        with project_file.open("r") as f:
            projects = json.load(f)
    except Exception:
        return None

    if project_id and project_id in projects:
        return projects[project_id]
    if projects:
        first_id = next(iter(projects))
        return projects[first_id]
    return None


# ════════════════════════════════════════════════════════════════════════════
# Doctor command
# ════════════════════════════════════════════════════════════════════════════

def cmd_doctor(args):
    """Run self-diagnostics and report PASS/FAIL/BLOCKED/NOT APPLICABLE."""
    results = run_doctor()
    print(format_doctor(results))

    # Also check agent integration status
    config = load_config()
    if config:
        agents = detect_agents()
        status = get_integration_status(agents, config)
        print("\nAgent integrations:")
        for agent in status:
            print(f"  {agent['name']} ({agent['type']}):")
            print(f"    Detected: {'Yes' if agent['detected'] else 'No'}")
            print(f"    Configured: {'Yes' if agent['configured'] else 'No'}")
            print(f"    Hooks installed: {'Yes' if agent['hooks_installed'] else 'No'}")
            if agent["compatibility_issues"]:
                print(f"    Issues: {', '.join(agent['compatibility_issues'])}")

    # Return exit code based on overall status
    if results["overall"] == "FAIL":
        return 1
    if results["overall"] == "BLOCKED":
        return 2
    return 0


# ════════════════════════════════════════════════════════════════════════════
# Repair command
# ════════════════════════════════════════════════════════════════════════════

def cmd_repair(args):
    """Repair known configuration problems safely."""
    config = load_config()
    if not config:
        print("No configuration found. Run setup first.")
        return 1

    repairs = []

    # 1. Re-install MCP configs for configured agents
    agents = detect_agents()
    for agent_info in config.get("agents", []):
        name = agent_info["name"]
        agent_type = agent_info["type"]
        if name in agents and agents[name]["detected"]:
            try:
                mcp_path = configure_mcp(
                    agent_type,
                    config.get("project", "esp-brain-v1"),
                    config.get("client", "hermes"),
                    Path(config["token_file"]).read_text().strip(),
                    config["endpoint"],
                    Path(config["trust_file"]),
                )
                repairs.append(f"Re-installed MCP config for {name}: {mcp_path}")
            except Exception as e:
                repairs.append(f"Failed to repair MCP config for {name}: {e}")

    # 2. Re-install hooks for supported agents
    for agent_info in config.get("agents", []):
        name = agent_info["name"]
        agent_type = agent_info["type"]
        if name in agents and agents[name]["detected"] and agent_type in AGENT_HOOK_INSTALLERS:
            try:
                installer = AGENT_HOOK_INSTALLERS[agent_type]
                hooks_dir, hooks_config = installer(
                    config.get("client", "hermes"),
                    config.get("project", "esp-brain-v1"),
                    "general",
                )
                repairs.append(f"Re-installed hooks for {name}: {hooks_dir}")
            except Exception as e:
                repairs.append(f"Failed to repair hooks for {name}: {e}")

    # 3. Flush offline queue
    try:
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from lifecycle_adapter import create_adapter
        adapter = create_adapter(
            config.get("client", "hermes"),
            config.get("project", "esp-brain-v1"),
        )
        result = adapter.flush_pending()
        repairs.append(f"Flushed offline queue: {result['saved']} saved, {result['failed']} failed")
    except Exception as e:
        repairs.append(f"Failed to flush queue: {e}")

    print("Repair results:")
    for r in repairs:
        print(f"  - {r}")
    print("Repair complete.")
    return 0


# ════════════════════════════════════════════════════════════════════════════
# Main entry point
# ════════════════════════════════════════════════════════════════════════════

def main():
    parser = argparse.ArgumentParser(description="ESP Brain setup and configuration")
    parser.add_argument("--check", action="store_true", help="Verify configuration")
    parser.add_argument("--status", action="store_true", help="Show agent integration status")
    parser.add_argument("--doctor", action="store_true", help="Run self-diagnostics")
    parser.add_argument("--repair", action="store_true", help="Repair known configuration problems")
    parser.add_argument("--uninstall", action="store_true", help="Remove configuration")
    parser.add_argument("--force", action="store_true", help="Force overwrite/remove without confirmation")
    parser.add_argument("--agent", choices=["hermes", "codex", "claude"], help="Configure specific agent")
    parser.add_argument("--json", action="store_true", help="Structured JSON output for machine reading")
    args = parser.parse_args()

    if args.doctor:
        results = run_doctor()
        if args.json:
            print(json.dumps(results, indent=2))
        else:
            print(format_doctor(results))
        if results["overall"] == "FAIL":
            return 1
        if results["overall"] == "BLOCKED":
            return 2
        return 0

    if args.repair:
        return cmd_repair(args)

    if args.check:
        return setup_cmd_check(args)

    if args.status:
        # Reuse the setup status command
        return setup_cmd_check(args)  # cmd_check now includes status info

    if args.uninstall:
        # Reuse setup uninstall
        from setup import cmd_uninstall
        return cmd_uninstall(args)

    # Interactive setup (default)
    from setup import cmd_setup
    return cmd_setup(args)


if __name__ == "__main__":
    sys.exit(main())
