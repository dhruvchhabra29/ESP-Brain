#!/bin/bash
# full_setup.sh — Complete ESP Brain setup with hardware flashing
# Run from the ESP-Brain repo root

set -e

echo "🧠 ESP Brain Full Setup (with Hardware)"
echo "========================================="
echo ""

# Check Python
if ! command -v python3 &> /dev/null; then
    echo "❌ Python 3 not found. Please install Python 3.9+"
    exit 1
fi
echo "✅ Python: $(python3 --version)"

# Check git
if ! command -v git &> /dev/null; then
    echo "❌ git not found. Please install git"
    exit 1
fi
echo "✅ git: $(git --version)"

# Install pyserial
echo "📦 Installing Python dependencies..."
pip install -q pyserial
echo "✅ pyserial installed"

# Ask for USB port
echo ""
echo "🔌 Hardware Setup"
echo "------------------"
echo "Connect your ESP32-S3 via USB-C cable"
echo ""
read -p "Enter USB port (e.g., /dev/ttyUSB0, /dev/cu.usbmodem..., COM3): " PORT

if [ -z "$PORT" ]; then
    echo "❌ No port provided. Exiting."
    exit 1
fi

# Check if ESP-IDF is installed
if [ -z "$IDF_PATH" ]; then
    echo ""
    echo "📥 Installing ESP-IDF v5.5.6..."
    mkdir -p ~/esp
    cd ~/esp
    if [ ! -d "esp-idf" ]; then
        git clone --recursive https://github.com/espressif/esp-idf.git -b v5.5.6
    fi
    cd esp-idf
    ./install.sh esp32s3
    source ./export.sh
    echo "✅ ESP-IDF installed and sourced"
else
    echo "✅ ESP-IDF already at $IDF_PATH"
    source $IDF_PATH/export.sh
fi

# Build firmware
echo ""
echo "🔨 Building firmware..."
cd "$(dirname "$0")/../firmware"
idf.py -B build set-target esp32s3
idf.py build
echo "✅ Firmware built"

# Flash
echo ""
echo "⚡ Flashing to ESP32 at $PORT..."
idf.py -p "$PORT" flash
echo "✅ Flashed successfully!"

# Test
echo ""
echo "🧪 Running quick hardware test..."
cd ..
python3 tests/hardware/vault_workflow.py --port "$PORT"
echo ""
echo "✅ Hardware test passed!"

echo ""
echo "🎉 ESP Brain is ready!"
echo ""
echo "Next steps:"
echo "  python3 brain.py --hotspot    # Start private Wi-Fi"
echo "  python3 brain.py --find 'x'   # Search memories"
echo "  python3 brain.py              # Interactive chat"
echo ""
echo "📖 Read SETUP.md for agent integration"