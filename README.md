# Synthetic quota display for Smart Weather Clock (ESP32-C2)

Firmware for the AliExpress "Smart Weather Clock" (item 1005011924447121, the
Geekmagic-style 50 mm square desk clock with a 1.54-inch 240×240 screen) that
shows two remaining Synthetic quotas, each out of 100:

- **SEARCH** — remaining hourly search quota, from `search.hourly`.
- **GENERAL** — remaining weekly plan/credit quota, from `planWeeklyLimit` (with legacy fallbacks).

The screen is always visible at low brightness. Wi-Fi is powered down between polls, the CPU enters light sleep, and the whole UI shifts every 30 minutes to limit burn-in.

## Hardware

The board inside this clock (PCB marked v1.3 20251226) is a completely different design from the ESP32 TTGO T-Display:

- **SoC:** ESP32-C2 / ESP8684 (revision 2.0), single-core RISC-V up to 120 MHz, 272 KB SRAM, Wi-Fi 4 + BLE 5.
- **Flash:** 4 MB in-package flash, DIO, 60 MHz. The stock firmware header reports ESP32-C2, 4 MB, DIO 60 MHz, and an ESP-IDF v5.5.1 application.
- **Crystal:** 26.000 MHz (`CONFIG_XTAL_FREQ_26=y`; the ESP32-C2 default is 40 MHz).
- **USB-C / USB-UART:** power only on current units. The PCB has a CH340C footprint, but the chip is **not populated** (cost-saving revision) and the ESP32-C2 has no USB peripheral. Flashing, the serial console, and the stock-firmware backup therefore need an external **3.3 V USB-UART adapter** connected to the UART0 pads.
- **UART0 pads:** TX = GPIO20, RX = GPIO19, plus GND (and 3V3 if the clock is not powered from USB-C). Wire GPIO20 → adapter RXD, GPIO19 → adapter TXD, GND ↔ GND; never use 5 V TTL levels. The firmware console runs at 115200 baud, but the ROM boot log appears at 74880 baud because the ROM assumes a 40 MHz crystal with the fitted 26 MHz part; esptool detects and compensates for this automatically.
- **Download mode:** GPIO9 is the boot-mode strap (weak pull-up; low = download boot) and GPIO8 must be high while GPIO9 is low at reset. There is no onboard BOOT button or auto-reset transistor, so hold GPIO9 to GND while resetting/power-cycling the chip, then release it (or keep GPIO9 low for the whole flash session).
- **Programming header (board v1.2, 20251226):** the 6-pin header on the edge opposite the USB-C socket is, from the USB-C end: **RX** (GPIO19; silkscreen reads `TX`), **TX** (GPIO20), **3V3**, **E** (EN/reset), **9** (GPIO9), **G** (GND). A 3-wire UART hookup plus a jumper from `9` to `G` (download mode) and a momentary short of `E` to `G` (reset) is enough; no need to unplug USB-C. The back silkscreen also marks test vias for TXD0, RXD0, IO18, IO10, IO9, IO7, IO6, EN, and IO0–IO5.
- **Power:** USB-C 5 V only. There is **no battery**, battery sense, or ADC divider.
- **Display:** ST7789V, 1.54-inch 240×240, SPI mode 3, 40 MHz, BGR, inverted colors, no offset/gap.
- **Display pins:** SCLK GPIO 4, MOSI GPIO 6, DC (RS) GPIO 5, CS hardwired to GND, RST GPIO 1, backlight GPIO 18 (active low / inverted PWM).
- **Buttons/touch:** none. Setup mode is reached through the web portal triggers described below.
- **Wi-Fi:** 2.4 GHz station + setup SoftAP.

If you see the image shifted or with wrong colors on a board revision, adjust the panel settings in `main/board_display.c`.

## Versions

- ESP-IDF **v6.1.1** (latest stable at implementation time).
- RISC-V toolchain `riscv32-esp-elf` **esp-15.2.0_20251204** (the toolchain shipped with ESP-IDF v6.1.1).
- LVGL **9.6.1** via `espressif/esp_lvgl_port` **2.9.3**.
- `espressif/cjson` **1.7.19~2** (ESP-IDF 6 moved cJSON out of the built-in components).

Versions are pinned in `main/idf_component.yml`, `components/quota_core/idf_component.yml`, and `dependencies.lock`.

## Back up the stock firmware first

The stock firmware is not needed for this project, and there is no OTA path back to it unless you save it. Because the CH340C is unpopulated, first connect a 3.3 V USB-UART adapter to the UART0 pads (GPIO20 TX → adapter RXD, GPIO19 RX → adapter TXD, GND ↔ GND), put the ESP32-C2 into download mode (GPIO9 to GND, GPIO8 high, reset/power-cycle, then release GPIO9), and find the adapter's port (`/dev/cu.usbserial-*`, `/dev/cu.usbmodem*`, or `/dev/cu.SLAB_USBtoUART*`). Then read the full 4 MB flash before the first flash:

```sh
./tools/backup-firmware.sh /dev/cu.usbserial-XXXXXXXX
```

or manually (with the ESP-IDF environment active):

```sh
python -m esptool --chip esp32c2 --port /dev/cu.usbserial-XXXXXXXX --baud 460800 \
  read-flash 0 0x400000 backup-smartwc.bin
```

The script checks that the dump is exactly 4,194,304 bytes and prints its SHA-256. Restore later with:

```sh
python -m esptool --chip esp32c2 --port /dev/cu.usbserial-XXXXXXXX --baud 460800 \
  write-flash 0x0 backup-smartwc.bin
```

The chip stays in download mode after a manual flash until it is reset or power-cycled, so unplug GPIO9 from GND and power-cycle to boot the new firmware.

A known-good stock dump for the same hardware (taken with ESP-IDF v5.5.1) is also published at <https://github.com/J0k3r2k1/Smart-weather-clock>. Keep your own backup anyway: it is the only copy of your specific unit's calibration/configuration data.

## Build and flash

Install the ESP-IDF Installation Manager and ESP-IDF v6.1.1 with the ESP32-C2 toolchain:

```sh
brew tap espressif/eim
brew install eim
eim install -i v6.1.1 -t esp32c2
source "$HOME/.espressif/tools/activate_idf_v6.1.1.sh"
```

If your existing ESP-IDF v6.1.1 installation was created for `esp32` only, install the RISC-V toolchain and add it to `PATH` (or re-run `eim install -i v6.1.1 -t esp32c2`):

```sh
python "$IDF_PATH/tools/idf_tools.py" install riscv32-esp-elf
export PATH="$HOME/.espressif/tools/tools/riscv32-esp-elf/esp-15.2.0_20251204/riscv32-esp-elf/bin:$PATH"
```

From the project root (with the 3.3 V USB-UART adapter on UART0 and the chip in download mode, as described above):

```sh
idf.py set-target esp32c2
idf.py build
idf.py -p /dev/cu.usbserial-XXXXXXXX flash
```

`idf.py flash` uses the same esptool reset defaults as the backup script; because the board has no auto-reset wiring, keep GPIO9 held low for the flashing session and power-cycle after it finishes.

The default `sdkconfig.defaults` targets the 4 MB flash, DIO, 60 MHz flash clock, and 26 MHz crystal of this board. `partitions.csv` is an OTA-plus-factory recovery layout: NVS 0x9000 + 0x6000, phy_init 0xf000 + 0x1000, otadata 0x10000 + 0x2000, **factory 0x20000 + 0xc0000** (holds the ~656 KB recovery agent), **ota_0 0xe0000 + 0x180000**, and **ota_1 0x260000 + 0x180000**. Each OTA slot is 1.5 MB for the ~1.33 MB main image. Because the factory partition exists, `idf.py flash` targets it (and warns that the main app is too large for it); the main app is normally installed into an OTA slot over Wi-Fi. For UART recovery use `tools/flash-bootstrap.sh`, which writes the loader into factory and the new partition table, then upload `build/synthetic_quota_clock.bin` over its AP into `ota_0`.

`build/`, `sdkconfig`, and `managed_components/` are not committed. The component manager fetches the pinned dependencies on first configure/build.

### Tiny UART bootstrap loader (for unreliable serial links)

On boards with marginal jumper-wire UART connections and no auto-reset wiring, pushing the ~1.33 MB app over UART is slow and fragile. `bootstrap/` is a ~640 KB loader that contains only the Wi-Fi AP, HTTP server, and `esp_ota` — no display, TLS, or LVGL code:

1. Build it: `cd bootstrap && idf.py build`.
2. Enter download mode (GPIO9 held low) and run `tools/flash-bootstrap.sh /dev/cu.usbserial-0001`. The script uses the ROM loader (`--no-stub`, whose sync is far more reliable than the stub upload here), writes in 64 KB chunks with retries, and verifies every chunk by reading it back. It also wipes the stock NVS region.
3. Release GPIO9 and power-cycle. The clock starts an **open** `SyntheticQuota-XXXX` AP serving `http://192.168.4.1/`.
4. Join that network and upload `build/synthetic_quota_clock.bin` in the page. The loader writes the inactive OTA slot, verifies the image, switches the boot slot, and reboots into the real firmware.

The bootstrap holds no Wi-Fi or API credentials. Its access point is open so no display is needed to read a password; install the real firmware promptly. Once the real firmware runs, setup mode is WPA2 as described below.

### Wi-Fi stage-1, factory recovery, and no-hardware recovery paths

The stock firmware exposes an unauthenticated `POST /update_ota` on its open `Smart weather clock` AP (and on the LAN): any unsigned ESP32-C2 image whose filename starts with `SDC2` and is at most 782,336 bytes is written to the inactive stock slot and booted. That is used once to install `stage1/build/quota_stage1.bin` (672 KB), after which every update is Wi-Fi only:

1. Join the stock open AP `Smart weather clock` and check `http://192.168.4.1/version` (`SDC2 V1.2.0`).
2. Upload the stage-1 loader: `curl -F 'file=@stage1/build/quota_stage1.bin;filename=SDC2_stage1.bin' http://192.168.4.1/update_ota`.
3. Join the open `SyntheticQuota-Recovery-XXXX` AP. Upload `build/synthetic_quota_clock.bin` with the page at `http://192.168.4.1/` (or `tools/qflash.py flash build/synthetic_quota_clock.bin`). Stage-1 writes the main image raw to the new `ota_1` (0x260000), copies itself into the new `factory` recovery partition (0x20000), writes otadata selecting `ota_1`, and writes the new partition table last. The stock bootloader then boots the main firmware from `ota_1`.

After that, recovery is designed to need no UART or GPIO9 access:

- **Bootloader fallback:** if the selected OTA image is missing or invalid, the bootloader tries the other OTA slot and then the `factory` recovery image.
- **Boot-loop guard:** the main app increments a counter early in boot and clears it only once a poll completes or the setup portal is serving. After 5 unhealthy boots it erases otadata and restarts into factory recovery.
- **Power-cycle recovery:** short power cycles within 10 seconds open setup mode (existing trigger); continuing them escalates to factory recovery. The factory agent clears the counters so it cannot bounce straight back.
- **Setup portal recovery:** from the WPA2 setup page, a **Reboot to recovery** button (`POST /recover`), `tools/qflash.py recover`, or `tools/qflash.py flash` all work even if the web server is not involved. The setup portal also starts the QFLASH UDP service on port 6969.
- **Factory recovery agent:** boots into an open `SyntheticQuota-Recovery-XXXX` AP with no display dependency. It serves HTTP (`/install`, `/status`) on port 80 with fallbacks 8080/8081 **and** the independent QFLASH UDP service on port 6969. It can install firmware into `ota_0`/`ota_1`, choose the boot slot, or reboot back to factory.

`tools/qflash.py` is the independent UDP client: `status`, `flash <file> [--slot auto|0|1]`, `boot <slot>`, and `recover`. The protocol uses 512-byte block numbers with ACKs and retransmits, and every upload is verified with `esp_image_verify`/`esp_ota_end` before boot selection changes. The factory recovery partition is deliberately kept small and separate from both OTA slots, so a bad main firmware cannot take it out.

### Memory notes (ESP32-C2 has only 272 KB SRAM)

Compared with the original ESP32 T-Display firmware, this port trims RAM use:

- LVGL uses the C library allocator (`CONFIG_LV_USE_CLIB_MALLOC=y`) and a single 8-line RGB565 draw buffer (3.8 KB) instead of a double-buffered 24-line buffer.
- The TLS receive buffer is 8 KB (`CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN=8192`). That covers the ~5.6 KB certificate chain sent by `api.synthetic.new`, which negotiates TLS 1.2 with this build (TLS 1.3 is disabled).
- Wi-Fi buffers are reduced (`STATIC_RX_BUFFER_NUM=2`, `DYNAMIC_RX/TX_BUFFER_NUM=4`, `RX_BA_WIN=4`) and TCP windows are 4 KB.
- HTTP buffers and the response body stay at 1 KB / 512 B / 8 KB as in the reference firmware.

At link time the firmware uses about 52% of the available static DRAM (`idf.py size`), leaving roughly 90 KB of heap before runtime allocations. If you add features, watch `heap after poll` in the log and heap-allocate less.

## First boot and Wi-Fi/API-key setup

With no saved credentials, the display enters setup mode and starts a temporary WPA2 access point:

- SSID: `SyntheticQuota-XXXX`, where `XXXX` comes from the SoftAP MAC.
- A random 10-character password is shown on the display.
- Open `http://192.168.4.1` in a browser on the setup network (the display shows the URL too).
- Enter the Wi-Fi SSID and password, your Synthetic API key, and the refresh interval, then select **Save and connect**.

The setup network is WPA2-protected because the API key is submitted over the local HTTP page. There is intentionally no captive-portal DNS responder; use the displayed URL. Re-provisioning requires re-entering the Wi-Fi password and can leave the API-key field blank to keep the saved key.

After **Save and connect**, the display stops the setup access point and switches to a connection status screen. It shows **CONNECTING**, **SYNCING CLOCK**, and **FETCHING QUOTA** while connecting, and keeps a clear error such as **WIFI ERROR** (network not found, wrong password, timeout), **CLOCK ERROR**, **CHECK API KEY**, or **OFFLINE** on screen with a short explanation. If a phone or computer still lists `SyntheticQuota-XXXX` after saving, forget that network on the client; the display is no longer broadcasting it.

Credentials and the refresh interval are stored in NVS and survive reboots and power loss. Provisioning writes Wi-Fi credentials, any changed API key, and the refresh interval through one NVS handle and one commit. NVS is plain flash, not encrypted; anyone with physical access to the flash can read the saved values. No API key or Wi-Fi password is written to source, logs, or the HTML form.

### Entering setup mode and erasing credentials

There are no physical buttons on this clock. Setup mode starts automatically when:

1. there are no saved credentials (first boot);
2. the station fails to join the saved Wi-Fi **3 times in a row**;
3. Synthetic rejects the saved API key (HTTP 401/403); or
4. the clock is **power-cycled twice in a row**, unplugging each time within 10 seconds of boot (the buttonless equivalent of holding both buttons). A normal boot only clears its armed flag after 10 seconds of uptime, so ordinary power cuts do not trigger setup.

When credentials already exist, the setup access point stays up for 10 minutes without activity, then shuts down and polling resumes using the existing backoff schedule. If credentials were erased or saved from the page, the portal closes immediately after the response is sent.

To erase only the saved Wi-Fi SSID/password and Synthetic API key (the refresh interval is kept), use **Erase credentials** on the setup page and confirm. When a Synthetic API key is saved, erasing also requires entering that key, so someone who only has the setup AP password cannot drop the key gate described below. The setup AP stays up so new values can be entered. Deleting the NVS entries is not a secure physical wipe of flash wear-levelled pages.

## Controls

| Action | Result |
| - | - |
| No buttons / no touch | The clock is configured entirely through the setup AP page. |
| Refresh interval | Selected in the setup page: 1 → 5 → 15 → 30 → 60 minutes (default 5). |
| 3 consecutive Wi-Fi failures | Enter setup mode automatically. |
| API key rejected (401/403) | Enter setup mode automatically so the key can be corrected. |
| Two quick power cycles | Enter setup mode (unplug within 10 s of each boot, twice). |
| Continue quick power cycles | Escalate to factory recovery (open `SyntheticQuota-Recovery-XXXX` AP). |
| Reboot to recovery (setup page) | Erase otadata and restart into factory recovery. |
| Erase credentials (setup page) | Remove Wi-Fi and API key, stay in setup mode (saved API key required). |
| Download firmware (setup page) | Download the running app image (`firmware.bin`) — never NVS or credentials. |
| Upload firmware (setup page) | Verify and flash a `.bin` into the inactive OTA slot, then reboot (saved API key required). |

The selected interval persists in NVS. A manual refresh gesture does not exist on this hardware; the device polls on its schedule.

## Firmware dump and wireless updates (OTA)

After the first UART flash, the firmware can be downloaded and updated entirely over the setup access point — no UART adapter needed:

1. Enter setup mode (first boot, 3 failed joins, rejected API key, or **two quick power cycles**).
2. Join `SyntheticQuota-XXXX` with the WPA2 password shown on the clock.
3. Open `http://192.168.4.1`.
4. Use the **Firmware** section at the bottom of the page:
   - **Download firmware.bin** serves only the currently running app partition (`esp_ota_get_running_partition()`), trimmed to the image length from `esp_image_get_metadata()`. It contains no Wi-Fi password, Synthetic API key, NVS, bootloader, partition table, or otadata. The same file can be uploaded back via OTA.
   - **Upload firmware** sends the `.bin` as a raw POST body to `/ota`. The device writes it to the inactive OTA slot with `esp_ota_begin`/`esp_ota_write`/`esp_ota_end`, verifies the image (ESP32-C2 chip ID, segments, checksum, hash), calls `esp_ota_set_boot_partition`, replies, and restarts. NVS credentials and the refresh interval are left untouched.

### Firmware access control and credentials

- The firmware endpoints only run while the setup AP is active; there is no OTA server while the clock is polling normally. A normal running clock can be forced into setup mode with the two-quick-power-cycle gesture, or into the open factory recovery AP by continuing the cycles or by a boot loop. The factory recovery AP is open by design (there is no display in recovery) and serves only firmware installation/status; it stores no credentials.
- The setup AP is WPA2 with a random 10-character password shown only on the clock's display. Joining it requires seeing the display or knowing that password.
- **OTA upload requires the saved Synthetic API key.** The key is entered in the Firmware section, sent as an `X-OTA-Key` header over the WPA2 AP, compared on-device with the key saved in NVS, and never rendered back into the page. If no API key is saved yet (first boot) there are no credentials to protect, so upload is allowed without one. This stops someone who only has the setup AP password from flashing arbitrary firmware that reads NVS and exfiltrates the Wi-Fi password or API key.
- **Erase credentials** also requires the saved API key when one exists, so it cannot be used to drop the key gate and then flash without it.
- The firmware dump endpoint never touches NVS (0x9000–0xf000) or any other partition; it reads only the running app slot. Even so, the program image itself contains no credentials because the firmware never bakes them in.
- OTA rollback is enabled in the project bootloader (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`), but the stock bootloader left in place by the Wi-Fi path may not enforce it; the factory recovery partition, boot-loop guard, and power-cycle/`/recover` paths provide the fallback without relying on rollback support. The main app still calls `esp_ota_mark_app_valid_cancel_rollback()`.
- Physical access to the flash still reveals credentials: NVS is plain flash, and the unpopulated CH340C/UART0 pads or direct flash access remain available to someone with the board in hand. The wireless controls are not a substitute for flash encryption.

## Display

- When no quota has been loaded yet, the screen shows a connection status view instead of the two quota rows. This includes boot with saved credentials and the period right after setup, so connection progress and Wi-Fi/API failure reasons are visible on the display.
- Dark background, two rows: **GENERAL** then **SEARCH**, each with a large integer (`97/100`) and a progress bar.
- Remaining values are clamped to 0–100 and rounded to the nearest integer. A missing or invalid slot shows `--/100`.
- Values are green at ≥ 50, amber at 20–49, and red below 20. Values kept from an earlier successful fetch are dimmed and the status line reports the failure.
- Header shows connection state. Footer shows `Updated HH:MM UTC` and the selected interval.
- **Burn-in mitigation:** the entire UI container cycles through six small offsets every 30 minutes. The shift is a separate radio-free wake and coalesces with a poll if both are due.
- Backlight stays on at 18% PWM on GPIO 18 (active low). This is deliberate (the display is always visible); adjust `board_set_backlight_percent(18)` in `main/board_display.c` if needed. The LEDC timer uses the XTAL clock and the channel uses `LEDC_SLEEP_MODE_KEEP_ALIVE`, so the PWM output (and backlight) stays on while the CPU is in manual light sleep. The ESP32-C2 has no RC_FAST LEDC clock source, which is why XTAL is selected instead of the classic ESP32's RC_FAST.
- The screen has no rotation (`swap_xy = false`) because the glass is square 240×240.

## Polling, power, and network behavior

Wi-Fi is a short-lived session, not a persistent connection:

1. Waking from light sleep starts netif/Wi-Fi and connects using saved credentials.
2. The first connection runs SNTP; time is resynchronized at most once per 24 hours. TLS certificate validation is always enabled and needs a valid clock.
3. One HTTPS request fetches `GET https://api.synthetic.new/v2/quotas` with `Authorization: Bearer <key>`, `Accept: application/json`, and `Accept-Encoding: identity`.
4. Wi-Fi is stopped and deinitialized, then pending LVGL updates are flushed synchronously (and the final SPI DMA chunk allowed to finish) before the next poll/shift deadline is armed and the CPU enters manual light sleep, so a newly completed view is visible immediately instead of waiting for the next wake.

`esp_wifi_stop()` alone can leave the radio domain powered; the firmware also calls `esp_wifi_deinit()` on every session close. Bluetooth is never initialized. There is no battery measurement; the only wake source for light sleep is the timer.

Scheduling:

- Normal next poll: selected interval with ±10% jitter.
- Error retry: exponential from 60 s, capped at `max(30 min, selected interval)`, plus jitter.
- 401/403: status `CHECK KEY`, long backoff, and the setup AP opens so the key can be fixed.
- 429: honours a numeric `Retry-After` (bounded), otherwise normal backoff.
- Network/TLS/5xx/parse errors keep the last values as stale and report `NO WIFI`, `CLOCK ERR`, `OFFLINE`, or `API ERR`.
- There is never more than one fetch in flight.

### Quota mapping

The parser accepts the fields at the JSON root or under a `data` wrapper:

- Search: `search.hourly`, remaining = `(limit - requests) / limit * 100`.
- General, in order:
  1. `planWeeklyLimit.percentRemaining`;
  2. `weeklyTokenLimit.percentRemaining`;
  3. `rollingFiveHourLimit` (0 when `limited`, else `(max - remaining) / max * 100`);
  4. `subscription`, `(limit - requests) / limit * 100`.

Non-positive limits are unavailable; finite ratios are clamped to 0–100. `/quotas` requests do not consume Synthetic subscription quota, but jitter/backoff and the 1-minute minimum still avoid unnecessary requests.

## Tests

The pure quota parser and backoff logic have host tests using the managed cJSON source:

```sh
# Run idf.py build (or idf.py reconfigure) once first to fetch managed_components.
cmake -S tests/host -B tests/host/build
cmake --build tests/host/build
ctest --test-dir tests/host/build --output-on-failure
```

Covered cases include current `planWeeklyLimit` + `search.hourly`, `data` wrappers, legacy weekly/rolling/subscription responses, missing/invalid values, rounding/clamping, invalid JSON, jitter bounds, exponential backoff caps, auth backoff, and `Retry-After`.

## Limitations

- The first flash and bootloader recovery still require UART0 (external 3.3 V USB-UART adapter, GPIO20 TX / GPIO19 RX, GPIO9 low + GPIO8 high for download mode); USB-C is power-only on units without the CH340C. After that, app firmware can be dumped and updated over the setup AP.
- OTA is only served from the setup access point, not while the clock is connected to your home Wi-Fi. Enter setup mode with the two-quick-power-cycle gesture to dump or update firmware.
- OTA overwrites only the app slot, not the bootloader or partition table; a bad bootloader still needs UART.
- No buttons, touch input, or battery. Setup is reached via the automatic triggers listed above.
- No captive-portal DNS responder; connect manually to the setup network and open `http://192.168.4.1`.
- Changing the Wi-Fi network or API key while the saved network still works requires the two-quick-power-cycle trigger (or making the saved join fail three times).
- Credentials are in plain NVS; physical access to flash means access to credentials.
- Display time is UTC because no timezone/location setting is collected.
- The ESP32-C2 has 272 KB SRAM; the firmware is tuned for it (see Memory notes). TLS 1.3 is disabled and the TLS receive buffer is 8 KB; if TLS handshakes ever fail with a fragment-size error, raise `CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN` in `sdkconfig.defaults` and check free heap.
- Live end-to-end verification requires a real Wi-Fi network and Synthetic API key entered through the setup page; neither belongs in git. The stock-firmware read-back and flashing were not executed on the development machine used to create this repository because the unit has no populated CH340C and no external USB-UART adapter was attached; run `tools/backup-firmware.sh` first on the host with the adapter connected.
