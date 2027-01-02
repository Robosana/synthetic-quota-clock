#!/bin/sh
# Flash the new partition layout, the stage-1 factory recovery agent and the
# main firmware over UART0. Mirrors the final layout:
#
#   0x0       bootloader (main project build, rollback enabled)
#   0x8000    partition table (new layout, stage1/main/partition_table.bin)
#   0x10000   otadata (seq=2 -> ota_1, stage1/main/ota_data.bin)
#   0x20000   factory: stage1 recovery agent (stage1/build/quota_stage1.bin)
#   0x260000  ota_1: main firmware (build/synthetic_quota_clock.bin)
#
# With LAYOUT_ONLY=1 the script only erases NVS/phy_init and writes the
# partition table and otadata (about 11 KB). That is the minimal write needed
# to boot an already-present main image at 0x260000 (or fall back to the
# factory agent at 0x20000).
#
# The board has no auto-reset wiring and the dupont-wire UART link is marginal:
# this script uses the ROM loader (--no-stub), writes in small retried chunks
# and verifies each chunk by reading it back.
#
# Prerequisites:
#   - images built (idf.py build in ., stage1, bootstrap)
#   - clock in download mode (GPIO9 held low at reset)
#   - an external 3.3 V USB-UART adapter on UART0 (GPIO20 TX, GPIO19 RX, GND)
#
# Usage: tools/flash-bootstrap.sh [/dev/cu.usbserial-XXXX]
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
    echo "No USB-UART port found. Pass it explicitly: $0 /dev/cu.usbserial-0001" >&2
    exit 1
fi

PYTHON="${PYTHON:-python3}"
if ! "$PYTHON" -m esptool version >/dev/null 2>&1; then
    echo "esptool is not available in $PYTHON. Activate ESP-IDF first:" >&2
    echo "  source \"\$HOME/.espressif/tools/activate_idf_v6.1.1.sh\"" >&2
    exit 1
fi

ROOT=$(cd "$(dirname "$0")/.." && pwd)
MAIN=$ROOT/build
S1=$ROOT/stage1/build
LAYOUT_ONLY="${LAYOUT_ONLY:-0}"
BAUD="${BAUD:-115200}"
CHUNK="${CHUNK:-65536}"
TRIES="${TRIES:-20}"
WORK="${WORK:-/tmp/flash-bootstrap.$$}"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

PT="$ROOT/stage1/main/partition_table.bin"
OTADATA="$ROOT/stage1/main/ota_data.bin"
for f in "$PT" "$OTADATA"; do
    [ -f "$f" ] || { echo "Missing $f" >&2; exit 1; }
done
if [ "$LAYOUT_ONLY" != "1" ]; then
    for f in "$MAIN/bootloader/bootloader.bin" "$S1/quota_stage1.bin" \
             "$MAIN/synthetic_quota_clock.bin"; do
        [ -f "$f" ] || { echo "Missing $f - build main and stage1 first" >&2; exit 1; }
    done
fi

esp() {
    "$PYTHON" -m esptool --chip esp32c2 --no-stub --port "$PORT" --baud "$BAUD" \
        --before no-reset --after no-reset "$@" 2>&1
}

# Retry a single esptool command until it succeeds or TRIES is exhausted.
retry_cmd() {
    label="$1"; shift
    try=1
    while [ "$try" -le "$TRIES" ]; do
        out=$(esp "$@") && { echo "$label ok (attempt $try)"; return 0; }
        echo "$label attempt $try failed: $(echo "$out" | grep -a -E 'ERROR|A fatal' | tail -1)" >&2
        try=$((try + 1))
        sleep 2
    done
    echo "$label gave up - power-cycle the clock (GPIO9 held low) and re-run" >&2
    return 1
}

# Split an image into CHUNK-sized pieces, write each piece with retries and
# verify it by reading the same range back.
write_image() {
    addr="$1"
    file="$2"
    name=$(basename "$file")
    total=$(wc -c < "$file" | tr -d ' ')
    off=0
    while [ "$off" -lt "$total" ]; do
        piece="$WORK/$name.$off"
        len=$CHUNK
        [ $((off + len)) -gt "$total" ] && len=$((total - off))
        dd if="$file" of="$piece" bs=1 skip="$off" count="$len" 2>/dev/null
        at=$((addr + off))
        retry_cmd "write $name+$off @0x$(printf '%x' "$at")" write-flash "$at" "$piece" || return 1
        back="$WORK/$name.$off.back"
        try=1
        while [ "$try" -le "$TRIES" ]; do
            rm -f "$back"
            esp read-flash "$at" "$len" "$back" >/dev/null 2>&1 || true
            if [ -f "$back" ] && [ "$(wc -c < "$back" | tr -d ' ')" -eq "$len" ] && cmp -s "$piece" "$back"; then
                break
            fi
            echo "verify $name+$off attempt $try failed" >&2
            try=$((try + 1))
            sleep 2
        done
        if [ "$try" -gt "$TRIES" ]; then
            echo "verify $name+$off gave up - re-run the script" >&2
            return 1
        fi
        echo "verify $name+$off ok"
        off=$((off + len))
    done
}

# Wipe NVS and phy_init first.
retry_cmd "erase NVS/phy" erase-region 0x9000 0x7000
if [ "$LAYOUT_ONLY" = "1" ]; then
    write_image 0x10000 "$OTADATA"
    write_image 0x8000 "$PT"
    echo "Layout written and verified (otadata selects ota_1 at 0x260000)."
    echo "Release GPIO9 and power-cycle the clock."
    exit 0
fi
write_image 0x0 "$MAIN/bootloader/bootloader.bin"
write_image 0x10000 "$OTADATA"
write_image 0x20000 "$S1/quota_stage1.bin"
write_image 0x260000 "$MAIN/synthetic_quota_clock.bin"
write_image 0x8000 "$PT"

echo "New layout, factory agent and main firmware flashed and verified."
echo "Release GPIO9 and power-cycle the clock."
