#include "power.h"

#include <inttypes.h>

#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"

#include "board_display.h"

static const char *TAG = "power";

esp_err_t power_init(void)
{
    esp_pm_config_t pm = {
        .max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
        .min_freq_mhz = 40,
        .light_sleep_enable = false, /* manual sleep only, between radio sessions */
    };
    esp_err_t err = esp_pm_configure(&pm);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_pm_configure failed: %s", esp_err_to_name(err));
    }
    return err;
}

power_wake_t power_sleep_until(uint64_t deadline_us)
{
    uint64_t now = (uint64_t)esp_timer_get_time();
    if (deadline_us <= now) {
        return POWER_WAKE_NO_SLEEP;
    }
    uint64_t duration_us = deadline_us - now;

    esp_err_t err = esp_sleep_enable_timer_wakeup(duration_us);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "timer wake config failed: %s", esp_err_to_name(err));
        return POWER_WAKE_ERROR;
    }

    /* Hold the LVGL lock across both the flush and light sleep so the LVGL
     * task cannot queue another SPI transfer after the flush completes. */
    board_display_lock();
    board_display_flush_locked();
    err = esp_light_sleep_start();
    uint32_t causes = esp_sleep_get_wakeup_causes();
    board_display_unlock();

    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "light sleep returned %s", esp_err_to_name(err));
        return POWER_WAKE_ERROR;
    }

    ESP_LOGI(TAG, "woke from light sleep, causes=0x%" PRIx32, causes);
    return POWER_WAKE_TIMER;
}
