#include "time_sync.h"

#include <inttypes.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "time_sync";
static time_t s_last_sync;
static bool s_have_sync;

/* Anything before 2025 means the RTC has not been set by SNTP yet. */
#define VALID_EPOCH ((time_t)1735689600)

void time_sync_reset_status(void)
{
    s_last_sync = 0;
    s_have_sync = false;
}

bool time_sync_is_valid(void)
{
    time_t now = time(NULL);
    return now >= VALID_EPOCH;
}

bool time_sync_due(void)
{
    if (!time_sync_is_valid() || !s_have_sync) {
        return true;
    }
    time_t now = time(NULL);
    return now - s_last_sync >= 24 * 60 * 60;
}

esp_err_t time_sync_run(void)
{
    ESP_LOGI(TAG, "synchronizing clock via SNTP");
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_err_t err = esp_netif_sntp_init(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SNTP init failed: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(12000));
    esp_netif_sntp_deinit();

    time_t now = time(NULL);
    if (err == ESP_OK && now >= VALID_EPOCH) {
        s_last_sync = now;
        s_have_sync = true;
        ESP_LOGI(TAG, "clock synchronized: epoch=%" PRId64, (int64_t)now);
        return ESP_OK;
    }

    ESP_LOGW(TAG, "SNTP sync failed: %s", esp_err_to_name(err));
    return err == ESP_OK ? ESP_FAIL : err;
}

time_t time_sync_last_success(void)
{
    return s_last_sync;
}
