#!/usr/bin/env python3
"""
ESP Brain Codex hook - SessionStart.
Restores latest checkpoint from ESP Brain at Codex session startup.

Configured in ~/.codex/hooks.json. Reads hook event JSON from stdin,
invokes the lifecycle adapter, and outputs context for Codex.
"""

import sys
from pathlib import Path

# Add clients directory to path so we can import hook_client
clients_dir = Path(__file__).resolve().parent.parent.parent.parent
sys.path.insert(0, str(clients_dir))

from clients.hook_client import main

if __name__ == "__main__":
    sys.exit(main())
