# AGENT.md — Auto-Setup Guide for ESP-Brain

> **For any AI agent or human wanting to set up ESP-Brain from scratch.**
> Run this once, then your agents have permanent, portable, private memory forever.

---

## 🎯 One-Command Setup (Copy-Paste)

```bash
# 1. Clone & enter
git clone https://github.com/dhruvchhabra29/ESP-Brain && cd ESP-Brain

# 2. Install everything (Mac/Linux)
./install_tools.sh

# 3. Flash brain onto chip
./flash_brain.sh

# 4. Test it works
python brain.py "hello world"
# Should print: ✅ Saved as <id>

# 5. Add to your agent project
cp brain_agent_memory.py /your/project/
```

**Done.** Your agents now have permanent, portable, private memory. 🎉

---

## 📋 Detailed Step-by-Step (If Something Goes Wrong)

### Prerequisites
- **ESP32-S3 DevKit** (N16R8, 16MB flash, 8MB PSRAM) — ~$15
- **USB-C cable** (data + power)
- **Computer**: macOS, Linux, or Windows (WSL2)
- **Python 3.10+** (uses `pyserial`)

---

### 1. Install ESP-IDF (One-Time)

**macOS/Linux:**
```bash
# Install ESP-IDF v5.5.6
mkdir -p ~/esp && cd ~/esp
git clone -b v5.5.6 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf && ./install.sh esp32s3
source ./export.sh
```

**Windows (WSL2):**
```bash
# In WSL2 terminal:
sudo apt update && sudo apt install -y git python3 python3-venv
git clone -b v5.5.6 --recursive https://github.com/espressif/esp-idf.git ~/esp/esp-idf
cd ~/esp/esp-idf && ./install.sh esp32s3
echo 'source ~/esp/esp-idf/export.sh' >> ~/.bashrc
source ~/.bashrc
```

**Verify:**
```bash
idf.py --version
# Should show: ESP-IDF v5.5.6
```

---

### 2. Clone & Build ESP-Brain

```bash
# Clone repo
git clone https://github.com/dhruvchhabra29/ESP-Brain
cd ESP-Brain

# Build firmware (uses local ESP-IDF)
idf.py -C firmware set-target esp32s3
idf.py -C firmware build

# Flash to chip (plug in ESP32-S3 via USB first)
idf.py -C firmware -p /dev/ttyUSB0 flash   # Linux
# or
idf.py -C firmware -p /dev/cu.usbmodem* flash   # macOS
# or (Windows WSL)
idf.py -C firmware -p /dev/ttyUSB0 flash
```

**Success = "Done" + binary size ~1.2MB (20% free)**

---

### 3. Install Python Tools

```bash
# Install pyserial (for brain.py communication)
pip install pyserial

# Or use the provided script
./install_tools.sh
```

---

### 4. Test the Brain

```bash
# Quick save
python brain.py "test memory"
# ✅ Saved as <id>

# Search
python brain.py --find "test"
# MATCH <id> <hash> <size>

# AI summary
python brain.py --summary

# Interactive mode
python brain.py
# Type: remember "hello", find "hello", summary, hotspot, quit
```

---

## 🔌 Connect Hardware (If Using Real Chip)

### Find Your Port

**macOS:**
```bash
ls /dev/cu.usbmodem*
# e.g., /dev/cu.usbmodem5AB90796581
```

**Linux:**
```bash
ls /dev/ttyUSB*
# e.g., /dev/ttyUSB0
```

**Windows (WSL):**
```bash
ls /dev/ttyUSB*
# If empty: sudo usermod -a -G dialout $USER && newgrp dialout
```

### Update PORT in brain.py (if needed)
```python
# Edit brain.py line 25:
PORT = "/dev/cu.usbmodemXXXXXXXX"  # Your port here
```

---

## 🤖 Add to Your AI Agent Project

### 1. Copy the Memory Module
```bash
cp brain_agent_memory.py /your/agent/project/
```

### 2. Add to Your Agent (3 Lines)
```python
from brain_agent_memory import create_memory

# Real hardware
memory = create_memory("my-agent", mock=False)

# Or testing without hardware
memory = create_memory("my-agent", mock=True)
```

### 3. Use in Your Agent Loop
```python
# Auto-saves every 30s + on exit
memory.add_user_message("Research transformers")
memory.add_assistant_message("Transformers use self-attention...")
memory.add_tool_call("search", {"query": "transformer NLP"}, "47 papers")
memory.record_decision("Use BERT for classification", "Better for small data")
memory.learn_fact("BERT outperforms on small datasets", "paper_2024")

# Get context for LLM
context = memory.get_context(max_messages=20)

# Shift agent to new session/machine
new_memory = memory.shift_to("new-session", "coder-agent")
```

---

## 🔧 Troubleshooting

| Problem | Fix |
|---------|-----|
| `ModuleNotFoundError: serial` | `pip install pyserial` |
| `Permission denied /dev/ttyUSB0` | `sudo usermod -a -G dialout $USER && newgrp dialout` |
| "Port busy" | Unplug/replug USB, kill other `screen`/`python` processes |
| "Mount failed" | Type `eject` in brain.py, then `mount` again |
| Build fails | `idf.py -C firmware fullclean && idf.py -C firmware build` |
| Flash fails | Hold BOOT button while plugging in, then flash |

---

## 🧪 Run Hardware Tests (Verify Everything Works)

```bash
# Mount drive first
python brain.py -c "mount"

# Run test suite
python tests/hardware/vault_workflow.py --port /dev/ttyUSB0
python tests/hardware/context_checkpoint.py --port /dev/ttyUSB0
python tests/hardware/nim_probe.py --port /dev/ttyUSB0
python tests/hardware/nim_schedule.py --port /dev/ttyUSB0 self-test
```

**All green = ready for production!** ✅

---

## 📁 File Structure (What You'll See)

```
ESP-Brain/
├── brain.py                    # CLI tool (save, find, summary, hotspot)
├── brain_agent_memory.py       # Main agent memory module (copy this!)
├── brain.py                    # CLI entry point
├── firmware/                   # ESP32 firmware source
├── tests/                      # Hardware test suite
├── clients/                    # Python client libraries
└── README.md                   # This guide
```

---

## 🆘 Need Help?

| Issue | Where to Look |
|-------|---------------|
| Build errors | `idf.py -C firmware fullclean && idf.py -C firmware build` |
| Hardware not detected | Check USB cable (data + power), try different port |
| Brain.py errors | Run with `mock=True` for testing without hardware |
| GitHub Issues | https://github.com/dhruvchhabra29/ESP-Brain/issues |

---

## 🎉 You're Ready!

```bash
# Final verification
python brain.py "setup complete"
# ✅ Saved as <id>

# Your agents now have:
# - Permanent memory (survives power loss)
# - Portable memory (move between machines)
# - Private memory (encrypted, no cloud)
# - Shareable memory (private Wi-Fi hotspot)
# - Shiftable agents (one-line session/agent switching)
```

**Welcome to persistent AI memory!** 🧠✨

---

*ESP-Brain • Open Source • Apache 2.0 • Built on ESP32-S3*