#include "recovery.h"

#include <stdio.h>

#include "esp_log.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "recovery";
static const char *NS = "recguard";
static const char *KEY_TRIES = "tries";
/* Number of consecutive unhealthy boots before falling back to factory. */
#define RECOVERY_BOOT_GUARD_LIMIT 5u

static void reset_guard_tries(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NS, NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    nvs_set_u8(nvs, KEY_TRIES, 0);
    nvs_commit(nvs);
    nvs_close(nvs);
}

static void clear_boot_cycle_state(void)
{
    nvs_handle_t nvs;
    if (nvs_open("appcfg", NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    nvs_set_u8(nvs, "boot_arm", 0);
    nvs_set_u8(nvs, "boot_streak", 0);
    nvs_commit(nvs);
    nvs_close(nvs);
}

static esp_err_t erase_otadata(void)
{
    const esp_partition_t *ota = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, NULL);
    if (ota == NULL) {
        ESP_LOGE(TAG, "otadata partition not found");
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = esp_partition_erase_range(ota, 0, ota->size);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "otadata erase failed: %s", esp_err_to_name(err));
    }
    return err;
}

void recovery_boot_guard_check(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NS, NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    uint8_t tries = 0;
    nvs_get_u8(nvs, KEY_TRIES, &tries);
    if (tries >= RECOVERY_BOOT_GUARD_LIMIT - 1) {
        ESP_LOGW(TAG, "boot guard hit after %u unhealthy boots; going to factory recovery",
                 (unsigned)tries + 1u);
        nvs_set_u8(nvs, KEY_TRIES, 0);
        nvs_commit(nvs);
        nvs_close(nvs);
        recovery_reboot_to_factory();
        return;
    }
    nvs_set_u8(nvs, KEY_TRIES, (uint8_t)(tries + 1u));
    nvs_commit(nvs);
    nvs_close(nvs);
}

void recovery_mark_healthy(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NS, NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    uint8_t tries = 0;
    if (nvs_get_u8(nvs, KEY_TRIES, &tries) == ESP_OK && tries != 0) {
        nvs_set_u8(nvs, KEY_TRIES, 0);
        nvs_commit(nvs);
    }
    nvs_close(nvs);
}

esp_err_t recovery_prepare_factory_boot(void)
{
    /* Any deliberate trip to factory starts a fresh boot-guard and power-cycle
     * streak once the recovery agent reinstalls and boots the main firmware. */
    reset_guard_tries();
    clear_boot_cycle_state();
    return erase_otadata();
}

void recovery_reboot_to_factory(void)
{
    ESP_LOGW(TAG, "rebooting into factory recovery");
    recovery_prepare_factory_boot();
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
