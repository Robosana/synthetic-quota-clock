#!/bin/sh
# Read the full 4 MB flash of the Smart Weather Clock (ESP32-C2) before flashing.
# Usage: tools/backup-firmware.sh [/dev/cu.usbserial-XXXX]
set -eu

PORT="${1:-}"
if [ -z "$PORT" ]; then
    for candidate in /dev/cu.usbserial-* /dev/cu.wchusbserial* /dev/tty.usbserial-* /dev/tty.wchusbserial*; do
        [ -e "$candidate" ] || continue
        PORT="$candidate"
        break
    done
fi

if [ -z "$PORT" ] || [ ! -e "$PORT" ]; then
    echo "No CH340C USB-UART port found." >&2
    echo "Pass the device path explicitly, e.g.: $0 /dev/cu.usbserial-0001" >&2
    echo "If nothing appears, try a data-capable USB-C cable and port." >&2
    exit 1
fi

PYTHON="${PYTHON:-python3}"
if ! "$PYTHON" -m esptool version >/dev/null 2>&1; then
    echo "esptool is not available in $PYTHON. Activate ESP-IDF first:" >&2
    echo "  source \"\$HOME/.espressif/tools/activate_idf_v6.1.1.sh\"" >&2
    exit 1
fi

OUT="backup-smartwc-$(date +%Y%m%d-%H%M%S).bin"
echo "Reading 4 MB flash from $PORT into $OUT ..."
"$PYTHON" -m esptool --chip esp32c2 --port "$PORT" --baud 460800 read-flash 0 0x400000 "$OUT"
SIZE=$(wc -c < "$OUT" | tr -d ' ')
if [ "$SIZE" -ne 4194304 ]; then
    echo "Backup size is $SIZE bytes, expected 4194304. Do not flash over it!" >&2
    exit 1
fi
echo "Saved $OUT ($SIZE bytes)"
if command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$OUT"
else
    sha256sum "$OUT"
fi
echo "Restore with:"
echo "  $PYTHON -m esptool --chip esp32c2 --port $PORT --baud 460800 write-flash 0x0 $OUT"
