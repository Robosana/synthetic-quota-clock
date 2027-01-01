#!/bin/sh
# Flash the tiny OTA bootstrap loader (bootstrap/build) over UART0 instead of the
# full 1.4 MB firmware. The bootstrap is ~640 KB, brings up an open
# "SyntheticQuota-XXXX" access point and a one-page upload form, so the real
# firmware can then be installed over Wi-Fi with no further UART writes.
#
# The board has no auto-reset wiring and the dupont-wire UART link is marginal:
# this script uses the ROM loader (--no-stub), writes in small retried chunks
# and verifies each chunk by reading it back.
#
# Prerequisites:
#   - bootstrap built (cd bootstrap && idf.py build)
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
B=$ROOT/bootstrap/build
BAUD="${BAUD:-115200}"
CHUNK="${CHUNK:-65536}"
TRIES="${TRIES:-20}"
WORK="${WORK:-/tmp/flash-bootstrap.$$}"
mkdir -p "$WORK"
trap 'rm -rf "$WORK"' EXIT

for f in "$B/bootloader/bootloader.bin" "$B/partition_table/partition-table.bin" \
         "$B/ota_data_initial.bin" "$B/quota_ota_bootstrap.bin"; do
    [ -f "$f" ] || { echo "Missing $f - build the bootstrap first (cd bootstrap && idf.py build)" >&2; exit 1; }
done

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

# Wipe stock NVS (saved Wi-Fi SSID/password) and phy_init first.
retry_cmd "erase NVS/phy" erase-region 0x9000 0x7000
write_image 0x0 "$B/bootloader/bootloader.bin"
write_image 0x8000 "$B/partition_table/partition-table.bin"
write_image 0x10000 "$B/ota_data_initial.bin"
write_image 0x20000 "$B/quota_ota_bootstrap.bin"

echo "Bootstrap flashed and verified."
echo "Release GPIO9, power-cycle the clock, join the open SyntheticQuota-XXXX AP"
echo "and upload build/synthetic_quota_clock.bin at http://192.168.4.1/"
