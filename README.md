# ESP-Brain 🧠

**Your personal AI memory that lives on a tiny chip.**

Plug it into any computer via USB. It remembers everything your AI agents tell it, keeps it safe forever, and lets you move agents between machines instantly.

---

## What Is It?

A tiny computer (ESP32-S3) that plugs into USB. It gives your AI agents:

- **Permanent memory** — survives power loss, reboots, unplugging
- **Private** — encrypted, no cloud, no internet needed
- **Portable** — unplug, move to another computer, agents pick up where they left off
- **Shareable** — creates a private Wi-Fi hotspot so multiple computers can share memories

---

## Quick Start (5 Minutes)

### What You Need
- ESP32-S3 board (~$15) — [Amazon](https://amazon.com) / [Adafruit](https://adafruit.com)
- USB-C cable
- Computer (Mac, Windows, or Linux)

### 1. Get the Code
```bash
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain
```

### 2. Install Tools (one-time)
```bash
./install_tools.sh
```

### 3. Flash the Brain onto the Chip
```bash
./flash_brain.sh
```
*Wait for "Done" — the chip now has a brain inside!*

---

## Using It with Your AI Agents

### The Easiest Way (Python)
```python
from brain_agent_memory import create_memory

# One line — auto-generates session ID, uses real hardware
memory = create_memory("my-agent", mock=False)

# Use naturally in your agent
memory.add_user_message("Research transformers")
memory.add_assistant_message("Transformers use self-attention...")
memory.add_tool_call("search", {"query": "transformer NLP"}, "47 papers found")
memory.record_decision("Use BERT for classification", "Better for small data")
memory.learn_fact("BERT outperforms on small datasets", "paper_2024")

# Get context for LLM
context = memory.get_context(max_messages=20)

# Auto-saves every 30s + on exit
```

### Shift Agents Between Sessions/Machines (One Line!)
```python
# Move to new session (same agent, fresh session)
new_memory = memory.shift_to("session-002")

# Move to new agent type (researcher → coder)
coder_memory = memory.shift_to("session-003", "coder-agent")

# All context preserved: messages, decisions, facts, tools, tags
```

---

## Works with Your Favorite Frameworks

```python
# LangChain
from brain_agent_memory import LangChainMemory
memory = LangChainMemory("agent", "session", mock=False)
memory.add_user_message("Hello")

# CrewAI
from brain_agent_memory import CrewAIMemory
memory = CrewAIMemory("agent", "session", mock=False)
memory.save_task_output("task-1", "Research complete")

# AutoGen
from brain_agent_memory import AutoGenMemory
memory = AutoGenMemory("agent", "session", mock=False)
```

---

## Other Cool Features

| Feature | Command |
|---------|---------|
| **Private Wi-Fi Hotspot** | `python brain.py --hotspot` — creates private Wi-Fi for sharing |
| **AI Summary** | `python brain.py --summary` — AI summarizes all memories |
| **Search Memories** | `python brain.py --find "keyword"` |
| **Backup All Agents** | `backup_all_agents([mem1, mem2], "backup.json")` |
| **Restore from Backup** | `restore_agents("backup.json")` |

---

## Hardware (Optional but Recommended)

| Item | Cost | Purpose |
|------|------|---------|
| ESP32-S3 DevKit | ~$15 | The brain chip |
| USB-C cable | $5 | Power + data |
| Spare USB drive | $5 | Encrypted backup storage |

**Total: ~$25 one-time. No subscriptions. Ever.**

---

## Why ESP-Brain?

| Problem | Typical Solution | ESP-Brain |
|---------|------------------|-----------|
| Agent forgets after reboot | Vector DB + persistence config | ✅ Hardware encrypted drive |
| Move agent to another machine | Export/import configs | ✅ `memory.shift_to()` — one line |
| Multiple agents sharing memory | Redis/Postgres + config | ✅ Private Wi-Fi hotspot |
| Privacy | Cloud API keys | ✅ Air-gapped, encrypted, local |
| Cost | $5-50/month cloud | **$20 one-time** |

---

## Quick Commands Reference

```bash
# CLI tool (brain.py)
python brain.py "remember this"           # Quick save
python brain.py --find "milk"             # Search
python brain.py --summary                 # AI summary
python brain.py --hotspot                 # Start private Wi-Fi
python brain.py                           # Interactive chat mode

# Hardware tests (with ESP32 connected)
python tests/hardware/vault_workflow.py --port /dev/ttyUSB0
python tests/hardware/nim_probe.py --port /dev/ttyUSB0
python tests/hardware/nim_schedule.py --port /dev/ttyUSB0 self-test
```

---

## File Structure (Minimal)

```
your_project/
├── brain_agent_memory.py    # ← Only file needed for agents
├── brain.py                  # CLI tool (optional)
└── your_agent_code.py
```

---

## License

Apache 2.0 — Free for personal and commercial use.

---

**Made with ❤️ for AI agents that deserve to remember.**

*Built on ESP32-S3 • Encrypted • Offline-first • Open source*