#!/usr/bin/env python3
"""
ESP-Brain Simple Agent - One file, zero config, works instantly.
Like talking to a friend who remembers everything.

Usage:
    python brain.py                    # Interactive chat
    python brain.py "remember this"    # Quick save
    python brain.py --find "keyword"   # Search memories
    python brain.py --summary          # AI summary of all notes
"""

import sys
import json
import serial
from serial.tools import list_ports
import time
import hashlib
import secrets
import argparse
import os
from pathlib import Path

# ═══════════════════════════════════════════════════════════════
# CONFIG - Change these once, then forget
# ═══════════════════════════════════════════════════════════════
PORT = os.environ.get("ESP_BRAIN_PORT")
BAUD = 115200
TIMEOUT = 5

# ═══════════════════════════════════════════════════════════════
# CORE - Talk to the brain
# ═══════════════════════════════════════════════════════════════

class Brain:
    def __init__(self, port=None):
        self.port = port if port is not None else PORT
        self.ser = None
    
    def connect(self):
        """Open connection to ESP32"""
        if not self.port:
            ports = list(list_ports.comports())
            if len(ports) != 1:
                choices = ", ".join(port.device for port in ports) or "none"
                raise RuntimeError(
                    f"Set ESP_BRAIN_PORT to the ESP32 serial port. Detected: {choices}"
                )
            self.port = ports[0].device
        self.ser = serial.Serial(self.port, BAUD, timeout=TIMEOUT)
        time.sleep(0.5)
        self.ser.reset_input_buffer()
    
    def close(self):
        if self.ser:
            self.ser.close()
    
    def cmd(self, text, wait=0.5):
        """Send command, get response"""
        if not self.ser:
            self.connect()
        self.ser.write((text + "\n").encode())
        time.sleep(wait)
        out = []
        while self.ser.in_waiting:
            line = self.ser.readline().decode().strip()
            if line:
                out.append(line)
        return out
    
    def mount(self):
        """Mount the memory drive"""
        return self.cmd("mount", 3)
    
    def status(self):
        return self.cmd("status")
    
    def save(self, project, kind, grant, note_id, size, body):
        """Save a note: inbox-add project kind grant id size body"""
        return self.cmd(f'inbox-add {project} {kind} {grant} {note_id} {size} "{body}"')
    
    def search(self, query):
        return self.cmd(f'inbox-find {query}')
    
    def read(self, note_id):
        return self.cmd(f'inbox-read {note_id}')
    
    def ai_summary(self):
        """Ask AI to summarize all notes"""
        return self.cmd("nim-mock", 10)
    
    def list_all(self):
        return self.cmd("inbox-find ''")  # Empty query = all

    def send_frame(self, frame_bytes, wait=5):
        """Send raw frame bytes after link-start command"""
        if not self.ser:
            self.connect()
        self.ser.write(frame_bytes)
        time.sleep(wait)
        out = []
        while self.ser.in_waiting:
            line = self.ser.readline().decode().strip()
            if line:
                out.append(line)
        return out


# ═══════════════════════════════════════════════════════════════
# SIMPLE INTERFACE - One-liners for humans
# ═══════════════════════════════════════════════════════════════

def remember(text, project="life"):
    """Quick save: python brain.py "buy milk" """
    b = Brain()
    b.mount()
    note_id = secrets.token_hex(8)
    b.save(project, "note", "self", note_id, len(text), text)
    b.close()
    print(f"✅ Saved as {note_id}")

def find(query):
    """Search: python brain.py --find "milk" """
    b = Brain()
    b.mount()
    results = b.search(query)
    b.close()
    for r in results:
        print(r)

def summary():
    """AI summary: python brain.py --summary """
    b = Brain()
    b.mount()
    print("🤖 Thinking...")
    results = b.ai_summary()
    b.close()
    for r in results:
        print(r)

def chat():
    """Interactive mode: python brain.py """
    b = Brain()
    print("🧠 Brain ready. Type 'help' for commands, 'quit' to exit.")
    print()
    
    b.mount()
    print("📀 Drive mounted. Ready.")
    
    while True:
        try:
            user = input("💭 > ").strip()
        except (EOFError, KeyboardInterrupt):
            print("\n👋 Bye!")
            break
        
        if not user:
            continue
        if user in ("quit", "exit", "q"):
            break
        if user == "help":
            print("""
Commands:
  remember "text"     - Save a note
  find "keyword"      - Search notes
  read <id>           - Read a note
  list                - Show all notes
  summary             - AI summarizes everything
  hotspot             - Start private Wi-Fi
  quit                - Exit
            """)
            continue
        
        # Parse natural language
        parts = user.split(maxsplit=1)
        cmd = parts[0].lower()
        arg = parts[1] if len(parts) > 1 else ""
        
        if cmd == "remember":
            remember(arg)
        elif cmd == "find":
            find(arg)
        elif cmd == "read":
            out = b.read(arg)
            for r in out: print(r)
        elif cmd == "list":
            out = b.list_all()
            for r in out: print(r)
        elif cmd == "summary":
            summary()
        elif cmd == "hotspot":
            start_hotspot()
        else:
            print(f"❓ Unknown: {cmd}. Type 'help'.")


# ═══════════════════════════════════════════════════════════════
# HOTSPOT - One command to rule them all
# ═══════════════════════════════════════════════════════════════

def start_hotspot(ssid="MyBrain", password=None):
    """Start private Wi-Fi hotspot. Auto-generates cert if needed."""
    import subprocess
    
    if not password:
        password = secrets.token_urlsafe(12)
    
    cert_path = Path("cert.pem")
    key_path = Path("key.pem")
    
    # Generate cert if missing
    if not cert_path.exists():
        print("🔐 Generating security certificate...")
        subprocess.run([
            "openssl", "req", "-x509", "-newkey", "ec",
            "-pkeyopt", "ec_paramgen_curve:P-256",
            "-nodes", "-days", "365",
            "-subj", "/CN=192.168.4.1",
            "-addext", "subjectAltName=IP:192.168.4.1",
            "-out", str(cert_path), "-keyout", str(key_path)
        ], capture_output=True)
        print("✅ Certificate ready")
    
    # Build provisioning frame
    import json
    frame = json.dumps({
        "ssid": ssid, "password": password,
        "certificate": cert_path.read_text(),
        "key": key_path.read_text(),
        "peer_audit": True
    }, separators=(',', ':')).encode()
    
    print(f"📡 Starting hotspot '{ssid}' (password: {password})...")
    
    # Connect and reset ESP32 to ensure clean state
    b = Brain()
    b.connect()
    
    # Reset ESP32 to ensure clean state before hotspot
    b.ser.setDTR(False)
    b.ser.setRTS(True)
    time.sleep(0.1)
    b.ser.setRTS(False)
    time.sleep(3)
    
    # Wait for boot to complete
    while b.ser.in_waiting:
        line = b.ser.readline().decode().strip()
        if line and "STATE READY" in line:
            break
        elif line:
            pass  # Boot messages
    
    # Send link-start command immediately
    print(f"📡 Starting hotspot '{ssid}' (password: {password})...")
    b.ser.write(f"link-start {len(frame)}\n".encode())
    time.sleep(1)
    
    # Wait for BODY response
    out = []
    deadline = time.time() + 5
    while time.time() < deadline:
        if b.ser.in_waiting:
            line = b.ser.readline().decode().strip()
            if line:
                out.append(line)
                if "BODY" in line:
                    break
        else:
            time.sleep(0.1)
    
    if not any("BODY" in l for l in out):
        print("❌ No BODY response from ESP32")
        b.close()
        return
    
    # Send frame
    b.ser.write(frame)
    time.sleep(8)
    
    # Read response
    out = []
    deadline = time.time() + 10
    while time.time() < deadline:
        if b.ser.in_waiting:
            line = b.ser.readline().decode().strip()
            if line:
                out.append(line)
        else:
            time.sleep(0.1)
    
    for line in out:
        print(f"  {line}")
    
    if any("LINK active" in l for l in out):
        print(f"\n🎉 Hotspot running!")
        print(f"   Wi-Fi: {ssid}")
        print(f"   Pass:  {password}")
        print(f"   Web:   https://192.168.4.1/")
        print(f"\n📱 Share this with family/friends!")
    else:
        print("❌ Failed to start")
    
    b.close()


# ═══════════════════════════════════════════════════════════════
# MAIN - Handles all CLI patterns
# ═══════════════════════════════════════════════════════════════

def main():
    global PORT
    parser = argparse.ArgumentParser(description="ESP-Brain: Your personal memory")
    parser.add_argument("text", nargs="*", help="Quick save: brain.py remember this")
    parser.add_argument("--find", "-f", help="Search memories")
    parser.add_argument("--summary", "-s", action="store_true", help="AI summary")
    parser.add_argument("--hotspot", action="store_true", help="Start Wi-Fi hotspot")
    parser.add_argument("--port", default=PORT, help="Serial port")
    args = parser.parse_args()
    PORT = args.port
    
    # Pattern matching for natural usage
    if args.text:
        remember(" ".join(args.text))
    elif args.find:
        find(args.find)
    elif args.summary:
        summary()
    elif args.hotspot:
        start_hotspot()
    else:
        chat()


if __name__ == "__main__":
    main()
