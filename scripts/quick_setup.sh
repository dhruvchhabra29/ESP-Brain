#!/bin/bash
# quick_setup.sh — One-line ESP Brain setup for any project
# Usage: curl -sSL https://raw.githubusercontent.com/dhruvchhabra29/ESP-Brain/main/scripts/quick_setup.sh | bash

set -e

echo "🧠 ESP Brain Quick Setup"
echo "========================="

# Download the single memory file
echo "📥 Downloading brain_agent_memory.py..."
curl -sSL -o brain_agent_memory.py https://raw.githubusercontent.com/dhruvchhabra29/ESP-Brain/main/brain_agent_memory.py

# Install dependency
echo "📦 Installing pyserial..."
pip install -q pyserial

echo ""
echo "✅ Done! ESP Brain is ready to use."
echo ""
echo "Quick test:"
python3 -c "
from brain_agent_memory import create_memory
m = create_memory('test-agent', mock=True)
m.add_user_message('Hello ESP Brain!')
print('Memory:', m.get_context())
print('✅ Works!')
"
echo ""
echo "📖 Read SETUP.md for full documentation"
echo "🔗 Repository: https://github.com/dhruvchhabra29/ESP-Brain"