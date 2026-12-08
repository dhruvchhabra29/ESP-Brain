# AGENTS.md — Auto-Setup for ESP Brain

This file tells AI agents how to set up and use ESP Brain in any project.

---

## One-Line Setup for Any Project

```bash
curl -sSL https://raw.githubusercontent.com/dhruvchhabra29/ESP-Brain/main/scripts/quick_setup.sh | bash
```

Or manually:

```bash
# 1. Copy the single memory file into your project
curl -O https://raw.githubusercontent.com/dhruvchhabra29/ESP-Brain/main/brain_agent_memory.py

# 2. Install dependency (if not using mock mode)
pip install pyserial

# 3. Use it!
python -c "
from brain_agent_memory import create_memory
m = create_memory('my-agent', mock=True)
m.add_user_message('Hello ESP Brain!')
print(m.get_context())
"
```

---

## Full Setup (With Hardware)

### Prerequisites
- ESP32-S3 board (~$15) + USB-C cable
- Python 3.9+
- `git` and `curl`

### Automated Setup Script

```bash
# Download and run the full setup
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
./scripts/full_setup.sh
```

The script will:
1. Install ESP-IDF (build system for ESP32)
2. Install Python dependencies
3. Build the firmware
4. Flash it to your ESP32 (prompts for USB port)
5. Verify it works with a quick test

### Manual Steps (If Automated Fails)

```bash
# 1. Install ESP-IDF
mkdir -p ~/esp && cd ~/esp
git clone --recursive https://github.com/espressif/esp-idf.git -b v5.5.6
cd esp-idf && ./install.sh esp32s3
source ./export.sh

# 2. Build firmware
cd /path/to/ESP-Brain/firmware
idf.py -B build set-target esp32s3
idf.py build

# 3. Flash (replace PORT with your USB port, e.g., /dev/ttyUSB0 or COM3)
idf.py -p PORT flash

# 4. Test
python tests/hardware/vault_workflow.py --port PORT
```

---

## Using ESP Brain in Your Agents

### Minimal Import (One File)

```python
# Just copy brain_agent_memory.py to your project
from brain_agent_memory import create_memory

# Create memory for your agent
memory = create_memory(
    agent_id="researcher-001",
    session_id="session-001",
    mock=False  # Set True to test without hardware
)

# Use naturally
memory.add_user_message("Research quantum computing")
memory.add_assistant_message("Quantum computing uses qubits...")
memory.add_tool_call("search", {"query": "quantum algorithms"}, "10 papers found")
memory.record_decision("Use Qiskit for simulation", "Best Python support")

# Get context for LLM
context = memory.get_context(max_messages=20)
```

### Shift Between Sessions/Agents (One Line!)

```python
# Same agent, new session
new_session = memory.shift_to("session-002")

# Different agent type (e.g., researcher → coder)
coder = memory.shift_to("session-003", "coder-agent")

# All context preserved: messages, decisions, facts, tool calls, tags
```

### Framework Integrations

```python
# LangChain
from brain_agent_memory import LangChainMemory
memory = LangChainMemory("agent", "session", mock=False)

# CrewAI
from brain_agent_memory import CrewAIMemory
memory = CrewAIMemory("agent", "session", mock=False)

# AutoGen
from brain_agent_memory import AutoGenMemory
memory = AutoGenMemory("agent", "session", mock=False)
```

---

## Key Concepts (Simple Terms)

| Concept | What It Means |
|---------|---------------|
| **Agent ID** | Name for your AI (e.g., "researcher", "coder") |
| **Session ID** | Conversation instance (e.g., "session-001") |
| **Mock Mode** | Test without hardware — uses local file |
| **Shift** | Move all memory to new session/agent in one call |
| **Checkpoint** | Automatic save point you can restore from |

---

## Hardware Commands

```bash
# Start private Wi-Fi hotspot (share memory between computers)
python brain.py --hotspot

# Search all memories
python brain.py --find "keyword"

# AI summarizes everything
python brain.py --summary

# Interactive chat with your brain
python brain.py
```

---

## Troubleshooting

| Problem | Fix |
|---------|-----|
| "Port not found" | Run `ls /dev/tty*` (Mac/Linux) or check Device Manager (Windows) |
| "Permission denied" | `sudo usermod -a -G dialout $USER` (Linux), re-login |
| "Module not found" | `pip install pyserial` |
| Hardware not responding | Hold BOOT button while pressing RESET, then try flash again |

---

## For Contributors

### Run Tests

```bash
# Host tests (no hardware needed)
./tests/host/run.sh

# Hardware tests (ESP32 connected)
python tests/hardware/vault_workflow.py --port PORT
python tests/hardware/nim_probe.py --port PORT
```

### Build & Flash

```bash
cd firmware
idf.py build
idf.py -p PORT flash
```

### Code Style

- C: ESP-IDF style (clang-format)
- Python: Black, type hints required
- Commit messages: Conventional Commits

---

## License

Apache 2.0 — Free for personal and commercial use.

---

**Need help?** Open an issue at https://github.com/dhruvchhabra29/ESP-Brain/issues