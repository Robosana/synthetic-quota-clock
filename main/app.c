#include "app.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "backoff.h"
#include "board_display.h"
#include "power.h"
#include "quota_api.h"
#include "quota_parse.h"
#include "recovery.h"
#include "settings.h"
#include "setup_portal.h"
#include "time_sync.h"
#include "ui.h"
#include "wifi.h"

static const char *TAG = "app";

#define WIFI_CONNECT_TIMEOUT_MS 20000
#define BURNIN_INTERVAL_US (30LL * 60 * 1000 * 1000)
#define SETUP_ERROR_RETRY_US (5LL * 1000 * 1000)
/* This board has no buttons, so repeated failures or quick power cycles are the
 * only ways to re-open the setup access point. */
#define SETUP_FALLBACK_FAILURES 3u
#define BOOT_ARM_DELAY_US (10LL * 1000 * 1000)

typedef struct {
    app_settings_t settings;
    quota_snapshot_t snapshot;
    bool have_snapshot;
    bool stale;
    bool updated_valid;
    time_t last_updated;
    uint32_t failures;
    uint32_t connect_failures;
    uint64_t next_poll_us;
    uint64_t next_shift_us;
    bool setup_error_backoff;
    bool force_setup;
} app_ctx_t;

static app_ctx_t s_ctx;
static uint32_t s_setup_errors;

static int32_t random_jitter_permille(bool positive_only)
{
    if (positive_only) {
        return (int32_t)(esp_random() % (SCHEDULE_JITTER_PERMILLE + 1));
    }
    return (int32_t)(esp_random() % (2 * SCHEDULE_JITTER_PERMILLE + 1)) - SCHEDULE_JITTER_PERMILLE;
}

static uint64_t now_us(void)
{
    return (uint64_t)esp_timer_get_time();
}

static uint64_t interval_deadline_us(uint32_t base_ms, int32_t jitter)
{
    return now_us() + (uint64_t)schedule_apply_jitter(base_ms, jitter) * 1000ULL;
}

static void schedule_after_success(void)
{
    s_ctx.failures = 0;
    s_ctx.connect_failures = 0;
    s_ctx.stale = false;
    s_ctx.force_setup = false;
    s_ctx.next_poll_us = interval_deadline_us(s_ctx.settings.refresh_interval_s * 1000u,
                                               random_jitter_permille(false));
}

static void schedule_after_failure(uint32_t base_ms, bool positive_jitter_only)
{
    if (s_ctx.failures < 20) {
        s_ctx.failures++;
    }
    uint32_t delay_ms = schedule_apply_jitter(base_ms, random_jitter_permille(positive_jitter_only));
    s_ctx.next_poll_us = now_us() + (uint64_t)delay_ms * 1000ULL;
    ESP_LOGI(TAG, "next retry in %" PRIu32 " ms (failures=%" PRIu32 ")", delay_ms, s_ctx.failures);
}

static void show_stale_values(void)
{
    if (s_ctx.have_snapshot) {
        ui_set_quota(&s_ctx.snapshot, true);
    } else {
        ui_set_quota(NULL, false);
    }
}

static void show_poll_failure(const char *title, const char *detail, ui_status_t status)
{
    if (s_ctx.have_snapshot) {
        show_stale_values();
    } else {
        ui_show_connection(title, detail, status);
    }
}

static void format_wifi_failure(char *out, size_t out_len, esp_err_t err, uint8_t reason)
{
    const char *ssid = s_ctx.settings.wifi_ssid;
    if (err == ESP_ERR_TIMEOUT) {
        snprintf(out, out_len, "Timed out joining %s", ssid);
    } else if (reason == WIFI_REASON_NO_AP_FOUND ||
               reason == WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY ||
               reason == WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD ||
               reason == WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD) {
        snprintf(out, out_len, "Network not found: %s", ssid);
    } else if (reason == WIFI_REASON_AUTH_FAIL ||
               reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
               reason == WIFI_REASON_HANDSHAKE_TIMEOUT ||
               reason == WIFI_REASON_MIC_FAILURE) {
        snprintf(out, out_len, "Wrong password or security type for %s", ssid);
    } else if (reason != 0) {
        snprintf(out, out_len, "Could not join %s (reason %u)", ssid, reason);
    } else {
        snprintf(out, out_len, "Could not join %s", ssid);
    }
}

static void note_wifi_failure(void)
{
    if (s_ctx.connect_failures < 99u) {
        s_ctx.connect_failures++;
    }
    if (s_ctx.connect_failures >= SETUP_FALLBACK_FAILURES) {
        ESP_LOGW(TAG, "%" PRIu32 " consecutive Wi-Fi failures; opening setup mode",
                 s_ctx.connect_failures);
        s_ctx.force_setup = true;
    }
}

static void enter_setup_mode(bool first_boot);

static bool poll_once(void)
{
    if (!settings_has_credentials(&s_ctx.settings)) {
        return false;
    }

    char detail[96];
    snprintf(detail, sizeof(detail), "Wi-Fi: %s", s_ctx.settings.wifi_ssid);
    ui_set_status("CONNECT", UI_STATUS_WORKING);
    if (s_ctx.have_snapshot) {
        /* Keep the last values visible, but do not pretend they are fresh. */
        ui_show_main();
        ui_set_quota(&s_ctx.snapshot, s_ctx.stale);
    } else {
        ui_show_connection("CONNECTING", detail, UI_STATUS_WORKING);
    }

    quota_api_response_t response;
    memset(&response, 0, sizeof(response));

    esp_err_t err = wifi_sta_open(&s_ctx.settings);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Wi-Fi open failed: %s", esp_err_to_name(err));
        ui_set_status("NO WIFI", UI_STATUS_ERROR);
        s_ctx.stale = true;
        snprintf(detail, sizeof(detail), "Could not start the Wi-Fi radio");
        show_poll_failure("WIFI ERROR", detail, UI_STATUS_ERROR);
        note_wifi_failure();
        schedule_after_failure(schedule_error_base_ms(s_ctx.settings.refresh_interval_s * 1000u,
                                                      s_ctx.failures + 1),
                               false);
        goto cleanup;
    }

    err = wifi_sta_wait_connected(WIFI_CONNECT_TIMEOUT_MS);
    if (err != ESP_OK) {
        uint8_t reason = wifi_last_disconnect_reason();
        ESP_LOGW(TAG, "Wi-Fi connect failed or timed out: %s (reason=%u)",
                 esp_err_to_name(err), reason);
        ui_set_status("NO WIFI", UI_STATUS_ERROR);
        s_ctx.stale = true;
        format_wifi_failure(detail, sizeof(detail), err, reason);
        show_poll_failure("WIFI ERROR", detail, UI_STATUS_ERROR);
        note_wifi_failure();
        schedule_after_failure(schedule_error_base_ms(s_ctx.settings.refresh_interval_s * 1000u,
                                                      s_ctx.failures + 1),
                               false);
        goto cleanup;
    }
    s_ctx.connect_failures = 0;
    ui_set_status("UPDATING", UI_STATUS_WORKING);

    if (time_sync_due()) {
        if (!s_ctx.have_snapshot) {
            snprintf(detail, sizeof(detail), "Wi-Fi connected; checking time");
            ui_show_connection("SYNCING CLOCK", detail, UI_STATUS_WORKING);
        }
        err = time_sync_run();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "clock sync failed: %s", esp_err_to_name(err));
            ui_set_status("CLOCK ERR", UI_STATUS_ERROR);
            s_ctx.stale = true;
            show_poll_failure("CLOCK ERROR", "Could not sync time. Check internet access.",
                              UI_STATUS_ERROR);
            schedule_after_failure(schedule_error_base_ms(s_ctx.settings.refresh_interval_s * 1000u,
                                                          s_ctx.failures + 1),
                                   false);
            goto cleanup;
        }
    }

    if (!s_ctx.have_snapshot) {
        snprintf(detail, sizeof(detail), "Wi-Fi connected; loading Synthetic quotas");
        ui_show_connection("FETCHING QUOTA", detail, UI_STATUS_WORKING);
    }

    quota_api_result_t result = quota_api_fetch(s_ctx.settings.api_key, &response);
    ESP_LOGI(TAG, "quota fetch result=%d http=%d", (int)result, response.http_status);

    /* Tear the radio down before displaying or sleeping. */
    wifi_sta_close();

    switch (result) {
    case QUOTA_API_OK:
        s_ctx.snapshot = response.snapshot;
        s_ctx.have_snapshot = true;
        s_ctx.stale = false;
        s_ctx.last_updated = time(NULL);
        s_ctx.updated_valid = true;
        ui_set_quota(&s_ctx.snapshot, false);
        ui_show_main();
        ui_set_updated(true, s_ctx.last_updated);
        ui_set_status("LIVE", UI_STATUS_OK);
        schedule_after_success();
        break;
    case QUOTA_API_AUTH:
        s_ctx.stale = true;
        ui_set_status("CHECK KEY", UI_STATUS_ERROR);
        show_poll_failure("CHECK API KEY", "Synthetic rejected the saved API key.", UI_STATUS_ERROR);
        /* There are no buttons to re-open setup, so a rejected key opens the
         * setup AP for a while to let the key be corrected. */
        ESP_LOGW(TAG, "API key rejected; opening setup mode");
        s_ctx.force_setup = true;
        schedule_after_failure(schedule_auth_base_ms(s_ctx.settings.refresh_interval_s * 1000u),
                               false);
        break;
    case QUOTA_API_RATE_LIMIT:
        s_ctx.stale = true;
        ui_set_status("RATE LIMIT", UI_STATUS_WARN);
        show_poll_failure("RATE LIMITED", "API asked to slow down; retrying automatically.",
                          UI_STATUS_WARN);
        if (response.retry_after_s > 0) {
            schedule_after_failure(schedule_retry_after_ms(s_ctx.settings.refresh_interval_s * 1000u,
                                                           response.retry_after_s),
                                   true);
        } else {
            schedule_after_failure(schedule_error_base_ms(s_ctx.settings.refresh_interval_s * 1000u,
                                                          s_ctx.failures + 1),
                                   false);
        }
        break;
    case QUOTA_API_SERVER:
        s_ctx.stale = true;
        ui_set_status("API ERR", UI_STATUS_ERROR);
        snprintf(detail, sizeof(detail), "Synthetic server error (HTTP %d)", response.http_status);
        show_poll_failure("API ERROR", detail, UI_STATUS_ERROR);
        schedule_after_failure(schedule_error_base_ms(s_ctx.settings.refresh_interval_s * 1000u,
                                                      s_ctx.failures + 1),
                               false);
        break;
    case QUOTA_API_PARSE:
        s_ctx.stale = true;
        ui_set_status("API ERR", UI_STATUS_ERROR);
        show_poll_failure("API ERROR", "Could not read the quota response.", UI_STATUS_ERROR);
        schedule_after_failure(schedule_error_base_ms(s_ctx.settings.refresh_interval_s * 1000u,
                                                      s_ctx.failures + 1),
                               false);
        break;
    case QUOTA_API_NETWORK:
    default:
        s_ctx.stale = true;
        ui_set_status("OFFLINE", UI_STATUS_ERROR);
        show_poll_failure("OFFLINE", "Could not reach Synthetic. Check internet access.",
                          UI_STATUS_ERROR);
        schedule_after_failure(schedule_error_base_ms(s_ctx.settings.refresh_interval_s * 1000u,
                                                      s_ctx.failures + 1),
                               false);
        break;
    }

cleanup:
    wifi_sta_close();
    ESP_LOGI(TAG, "heap after poll: %" PRIu32 " bytes", (uint32_t)esp_get_free_heap_size());
    return true;
}

static void enter_setup_mode(bool first_boot)
{
    wifi_sta_close();
    s_ctx.stale = true;
    ui_set_status("SETUP", UI_STATUS_WORKING);

    ESP_LOGI(TAG, "entering setup mode (first_boot=%d)", first_boot);
    setup_result_t result = setup_portal_run(first_boot, &s_ctx.settings);
    /* Reload in all cases: the page can change Wi-Fi, key and interval. */
    app_settings_t reloaded;
    if (settings_load(&reloaded) == ESP_OK) {
        s_ctx.settings = reloaded;
    }
    ui_set_mode_setup(false);
    ui_set_interval(s_ctx.settings.refresh_interval_s);
    settings_boot_cycle_clear();
    s_ctx.failures = 0;
    s_ctx.connect_failures = 0;

    if (result == SETUP_RESULT_SAVED && settings_has_credentials(&s_ctx.settings)) {
        s_setup_errors = 0;
        ESP_LOGI(TAG, "setup saved; polling now");
        ui_set_status("CONNECT", UI_STATUS_WORKING);
        s_ctx.next_poll_us = now_us();
        s_ctx.setup_error_backoff = false;
    } else if (result == SETUP_RESULT_TIMEOUT) {
        s_setup_errors = 0;
        /* Keep whatever poll deadline was already scheduled; if it has passed,
         * the main loop polls immediately. */
        ESP_LOGI(TAG, "setup timed out; resuming");
        ui_set_status("RETRY", UI_STATUS_WARN);
        s_ctx.setup_error_backoff = false;
    } else if (result == SETUP_RESULT_ERROR) {
        s_setup_errors++;
        ESP_LOGE(TAG, "setup portal failed %" PRIu32 " time(s)", s_setup_errors);
        if (s_setup_errors >= 2) {
            ESP_LOGE(TAG, "setup portal unavailable; falling back to factory recovery");
            recovery_reboot_to_factory();
        }
        ui_set_status("SETUP ERR", UI_STATUS_ERROR);
        if (!s_ctx.have_snapshot) {
            ui_show_connection("SETUP ERROR", "Could not start the setup Wi-Fi.", UI_STATUS_ERROR);
        }
        s_ctx.next_poll_us = now_us() + SETUP_ERROR_RETRY_US;
        s_ctx.setup_error_backoff = true;
    }
}

void app_run(void)
{
    esp_err_t init_err = settings_init();
    if (init_err != ESP_OK) {
        ESP_LOGE(TAG, "settings init failed: %s; going to factory recovery",
                 esp_err_to_name(init_err));
        recovery_reboot_to_factory();
    }
    recovery_boot_guard_check();
    ESP_LOGI(TAG, "booting Synthetic quota display (Smart Weather Clock, ESP32-C2)");
    /* A freshly OTA-updated image is pending until it reaches this point; any
     * reboot before this call makes the bootloader roll back to the old slot. */
    esp_ota_mark_app_valid_cancel_rollback();
    settings_load(&s_ctx.settings);
    boot_cycle_action_t boot_action = settings_boot_cycle_check();
    if (boot_action == BOOT_CYCLE_RECOVERY) {
        ESP_LOGW(TAG, "recovery boot-cycle trigger; rebooting into factory recovery");
        recovery_reboot_to_factory();
    }

    board_display_init();
    ui_init();
    ui_set_interval(s_ctx.settings.refresh_interval_s);
    ui_set_updated(false, 0);
    ui_set_quota(NULL, false);

    power_init();
    ESP_ERROR_CHECK(wifi_stack_init());
    time_sync_reset_status();

    s_ctx.next_poll_us = now_us();
    s_ctx.next_shift_us = now_us() + BURNIN_INTERVAL_US;
    s_ctx.failures = 0;
    s_ctx.connect_failures = 0;
    s_ctx.force_setup = false;
    s_ctx.setup_error_backoff = false;
    s_ctx.stale = true;
    s_ctx.have_snapshot = false;

    uint64_t boot_arm_deadline = now_us() + BOOT_ARM_DELAY_US;
    bool boot_cycle_cleared = false;
    bool healthy_marked = false;

    if (!settings_has_credentials(&s_ctx.settings)) {
        ui_set_status("SETUP", UI_STATUS_WORKING);
    } else if (boot_action == BOOT_CYCLE_SETUP) {
        ESP_LOGI(TAG, "boot-cycle trigger; opening setup mode");
        ui_set_status("SETUP", UI_STATUS_WORKING);
        enter_setup_mode(false);
    } else {
        ui_set_status("BOOT", UI_STATUS_IDLE);
        ui_show_connection("STARTING", "Preparing Wi-Fi", UI_STATUS_IDLE);
    }

    for (;;) {
        uint64_t now = now_us();

        if (!boot_cycle_cleared && now >= boot_arm_deadline) {
            settings_boot_cycle_clear();
            boot_cycle_cleared = true;
        }

        /* First boot must enter setup before any polling. */
        if (!settings_has_credentials(&s_ctx.settings)) {
            if (s_ctx.setup_error_backoff && now < s_ctx.next_poll_us) {
                /* Wait for the retry backoff after an AP startup failure. */
            } else {
                enter_setup_mode(true);
                continue;
            }
        }

        now = now_us();
        if (now >= s_ctx.next_poll_us && settings_has_credentials(&s_ctx.settings)) {
            poll_once();
            if (!healthy_marked) {
                recovery_mark_healthy();
                healthy_marked = true;
            }
            now = now_us();
            if (s_ctx.force_setup) {
                s_ctx.force_setup = false;
                enter_setup_mode(false);
                continue;
            }
        }

        if (now >= s_ctx.next_shift_us) {
            ui_shift_burnin();
            s_ctx.next_shift_us = now + BURNIN_INTERVAL_US;
        }

        uint64_t deadline = s_ctx.next_poll_us < s_ctx.next_shift_us
                                ? s_ctx.next_poll_us
                                : s_ctx.next_shift_us;
        if (!boot_cycle_cleared && boot_arm_deadline < deadline) {
            deadline = boot_arm_deadline;
        }
        if (!settings_has_credentials(&s_ctx.settings) && s_ctx.next_poll_us < deadline) {
            deadline = s_ctx.next_poll_us;
        }

        if (deadline > now_us()) {
            power_wake_t wake = power_sleep_until(deadline);
            if (wake == POWER_WAKE_ERROR) {
                vTaskDelay(pdMS_TO_TICKS(1000));
            }
        } else {
            /* Due work should have run above; avoid a busy loop if a deadline
             * was exactly now. */
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}
