#!/bin/sh
# Read the full 4 MB flash of the Smart Weather Clock (ESP32-C2) before flashing.
# The onboard CH340C footprint is unpopulated; connect an external 3.3 V USB-UART
# adapter to UART0 (GPIO20 TX -> adapter RXD, GPIO19 RX -> adapter TXD, GND) and
# hold GPIO9 low (GPIO8 high) at reset to enter download mode first.
# Usage: tools/backup-firmware.sh [/dev/cu.usbserial-XXXX]
set -eu

PORT="${1:-}"
if [ -z "$PORT" ]; then
    for candidate in /dev/cu.usbserial-* /dev/cu.wchusbserial* /dev/cu.SLAB_USBtoUART* /dev/cu.usbmodem* \
                     /dev/tty.usbserial-* /dev/tty.wchusbserial* /dev/tty.usbmodem*; do
        [ -e "$candidate" ] || continue
        PORT="$candidate"
        break
    done
fi

if [ -z "$PORT" ] || [ ! -e "$PORT" ]; then
    echo "No USB-UART port found." >&2
    echo "Pass the port explicitly, e.g.: $0 /dev/cu.usbserial-0001" >&2
    echo "The clock has no populated CH340C; connect a 3.3 V USB-UART adapter to UART0:" >&2
    echo "  GPIO20 TX -> adapter RXD, GPIO19 RX -> adapter TXD, GND -> GND" >&2
    echo "Enter download mode with GPIO9 low (GPIO8 high) at reset, then retry." >&2
    exit 1
fi

PYTHON="${PYTHON:-python3}"
if ! "$PYTHON" -m esptool version >/dev/null 2>&1; then
    echo "esptool is not available in $PYTHON. Activate ESP-IDF first:" >&2
    echo "  source \"\$HOME/.espressif/tools/activate_idf_v6.1.1.sh\"" >&2
    exit 1
fi

OUT="backup-smartwc-$(date +%Y%m%d-%H%M%S).bin"
# The board has no auto-reset wiring: default to no-reset so the chip stays
# in the download mode entered manually via GPIO9. Override ESPTOOL_BEFORE /
# ESPTOOL_AFTER / BAUD if your adapter has DTR/RTS wired.
ESPTOOL_BEFORE="${ESPTOOL_BEFORE:-no-reset}"
ESPTOOL_AFTER="${ESPTOOL_AFTER:-no-reset}"
BAUD="${BAUD:-230400}"
echo "Reading 4 MB flash from $PORT into $OUT ..."
"$PYTHON" -m esptool --chip esp32c2 --port "$PORT" --baud "$BAUD" \
    --before "$ESPTOOL_BEFORE" --after "$ESPTOOL_AFTER" read-flash 0 0x400000 "$OUT"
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
echo "  $PYTHON -m esptool --chip esp32c2 --port $PORT --baud $BAUD --before $ESPTOOL_BEFORE --after $ESPTOOL_AFTER write-flash 0x0 $OUT"
