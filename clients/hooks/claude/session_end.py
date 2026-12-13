#!/usr/bin/env python3
"""
ESP Brain Claude Code hook - SessionEnd.
Saves final checkpoint to ESP Brain at Claude Code session termination.
"""
import sys
from pathlib import Path

clients_dir = Path(__file__).resolve().parent.parent.parent.parent
sys.path.insert(0, str(clients_dir))

from clients.hook_client import main

if __name__ == "__main__":
    sys.exit(main())
