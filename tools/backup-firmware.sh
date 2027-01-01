#!/bin/sh
# Read the full 4 MB flash of the Smart Weather Clock (ESP32-C2) before flashing.
# The onboard CH340C footprint is unpopulated; connect an external 3.3 V USB-UART
# adapter to UART0 (GPIO20 TX -> adapter RXD, GPIO19 RX -> adapter TXD, GND) and
# hold GPIO9 low (GPIO8 high) at reset to enter download mode first.
#
# The read is done in small chunks (default 64 KB) with retries, because the
# dupont-wire UART link on this board is marginal and a single continuous
# 4 MB read reliably dies part-way with "Invalid head of packet" or
# "No more data to read". Finished chunks are kept in .segments/ next to the
# output, so re-running the script resumes where it stopped (power-cycle the
# clock to restart the flasher stub if it went silent).
#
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

# The board has no auto-reset wiring: default to no-reset so the chip stays
# in the download mode entered manually via GPIO9. Override ESPTOOL_BEFORE /
# ESPTOOL_AFTER / BAUD / CHUNK if your adapter has DTR/RTS wired.
ESPTOOL_BEFORE="${ESPTOOL_BEFORE:-no-reset}"
ESPTOOL_AFTER="${ESPTOOL_AFTER:-no-reset}"
BAUD="${BAUD:-115200}"
CHUNK="${CHUNK:-65536}"
TRIES="${TRIES:-40}"
FLASH_SIZE=4194304

SEG_DIR="${SEG_DIR:-$PWD/.segments}"
mkdir -p "$SEG_DIR"

offset=0
while [ "$offset" -lt "$FLASH_SIZE" ]; do
    name=$(printf "%08x" "$offset")
    file="$SEG_DIR/seg-$name.bin"
    size=0
    [ -f "$file" ] && size=$(wc -c < "$file" | tr -d ' ')
    if [ "$size" -eq "$CHUNK" ]; then
        echo "offset 0x$name already present"
        offset=$((offset + CHUNK))
        continue
    fi
    try=1
    while [ "$try" -le "$TRIES" ]; do
        "$PYTHON" -m esptool --chip esp32c2 --port "$PORT" --baud "$BAUD" \
            --before "$ESPTOOL_BEFORE" --after "$ESPTOOL_AFTER" \
            read-flash "$offset" "$CHUNK" "$file" >/dev/null 2>"/tmp/backup-read.err" || true
        size=0
        [ -f "$file" ] && size=$(wc -c < "$file" | tr -d ' ')
        if [ "$size" -eq "$CHUNK" ]; then
            echo "offset 0x$name ok (attempt $try)"
            break
        fi
        echo "offset 0x$name attempt $try failed: $(grep -a ERROR "/tmp/backup-read.err" | tail -1)" >&2
        case "$(grep -a ERROR "/tmp/backup-read.err" | tail -1)" in
            *"No serial data received"*) sleep 6 ;;
            *) sleep 1 ;;
        esac
        try=$((try + 1))
    done
    if [ "$size" -ne "$CHUNK" ]; then
        echo "Gave up at offset 0x$name. Power-cycle the clock (GPIO9 held low)" >&2
        echo "and re-run this script; finished chunks are kept in $SEG_DIR." >&2
        exit 1
    fi
    offset=$((offset + CHUNK))
done

OUT="backup-smartwc-$(date +%Y%m%d-%H%M%S).bin"
i=0
: > "$OUT"
while [ "$i" -lt "$FLASH_SIZE" ]; do
    name=$(printf "%08x" "$i")
    cat "$SEG_DIR/seg-$name.bin" >> "$OUT"
    i=$((i + CHUNK))
done
SIZE=$(wc -c < "$OUT" | tr -d ' ')
if [ "$SIZE" -ne "$FLASH_SIZE" ]; then
    echo "Backup size is $SIZE bytes, expected $FLASH_SIZE. Do not flash over it!" >&2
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
