#include "settings.h"

#include <string.h>

#include "nvs.h"
#include "nvs_flash.h"

static const char *NS = "appcfg";

static const char *KEY_SSID = "ssid";
static const char *KEY_PASS = "pass";
static const char *KEY_API = "api_key";
static const char *KEY_INTERVAL = "interval";
static const char *KEY_BOOT_ARMED = "boot_arm";
static const char *KEY_BOOT_STREAK = "boot_streak";

static esp_err_t save_str(nvs_handle_t nvs, const char *key, const char *value)
{
    return nvs_set_str(nvs, key, value);
}

static void load_str(nvs_handle_t nvs, const char *key, char *out, size_t out_len)
{
    out[0] = '\0';
    size_t len = out_len;
    if (nvs_get_str(nvs, key, out, &len) != ESP_OK) {
        out[0] = '\0';
    }
}

static bool valid_interval(uint32_t interval_s)
{
    return interval_s >= SETTINGS_MIN_INTERVAL_S && interval_s <= SETTINGS_MAX_INTERVAL_S;
}

esp_err_t settings_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(nvs_flash_erase());
        err = nvs_flash_init();
    }
    return err;
}

esp_err_t settings_load(app_settings_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->refresh_interval_s = SETTINGS_DEFAULT_INTERVAL_S;

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NS, NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            return ESP_OK;
        }
        return err;
    }

    load_str(nvs, KEY_SSID, out->wifi_ssid, sizeof(out->wifi_ssid));
    load_str(nvs, KEY_PASS, out->wifi_password, sizeof(out->wifi_password));
    load_str(nvs, KEY_API, out->api_key, sizeof(out->api_key));

    uint32_t interval = SETTINGS_DEFAULT_INTERVAL_S;
    if (nvs_get_u32(nvs, KEY_INTERVAL, &interval) == ESP_OK && valid_interval(interval)) {
        out->refresh_interval_s = interval;
    }

    nvs_close(nvs);
    return ESP_OK;
}

bool settings_has_credentials(const app_settings_t *settings)
{
    return settings != NULL && settings->wifi_ssid[0] != '\0' && settings->api_key[0] != '\0';
}

bool settings_has_api_key(const app_settings_t *settings)
{
    return settings != NULL && settings->api_key[0] != '\0';
}

esp_err_t settings_save_wifi(const char *ssid, const char *password)
{
    if (ssid == NULL || password == NULL || ssid[0] == '\0' ||
        strlen(ssid) > SETTINGS_WIFI_SSID_MAX || strlen(password) > SETTINGS_WIFI_PASS_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = save_str(nvs, KEY_SSID, ssid);
    if (err == ESP_OK) {
        err = save_str(nvs, KEY_PASS, password);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

esp_err_t settings_save_api_key(const char *api_key)
{
    if (api_key == NULL || strlen(api_key) > SETTINGS_API_KEY_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = save_str(nvs, KEY_API, api_key);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

esp_err_t settings_save_interval(uint32_t interval_s)
{
    if (!valid_interval(interval_s)) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u32(nvs, KEY_INTERVAL, interval_s);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

esp_err_t settings_save_provisioning(const char *ssid, const char *password,
                                     const char *api_key, uint32_t interval_s)
{
    if (ssid == NULL || password == NULL || ssid[0] == '\0' ||
        strlen(ssid) > SETTINGS_WIFI_SSID_MAX || strlen(password) > SETTINGS_WIFI_PASS_MAX ||
        !valid_interval(interval_s) ||
        (api_key != NULL && strlen(api_key) > SETTINGS_API_KEY_MAX)) {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = save_str(nvs, KEY_SSID, ssid);
    if (err == ESP_OK) {
        err = save_str(nvs, KEY_PASS, password);
    }
    if (err == ESP_OK && api_key != NULL) {
        err = save_str(nvs, KEY_API, api_key);
    }
    if (err == ESP_OK) {
        err = nvs_set_u32(nvs, KEY_INTERVAL, interval_s);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

boot_cycle_action_t settings_boot_cycle_check(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NS, NVS_READWRITE, &nvs) != ESP_OK) {
        return BOOT_CYCLE_NONE;
    }
    uint8_t armed = 0;
    uint8_t streak = 0;
    nvs_get_u8(nvs, KEY_BOOT_ARMED, &armed);
    nvs_get_u8(nvs, KEY_BOOT_STREAK, &streak);

    if (armed == 1) {
        if (streak < 10) {
            streak++;
        }
    } else {
        streak = 0;
    }

    boot_cycle_action_t action = BOOT_CYCLE_NONE;
    if (streak >= BOOT_CYCLE_RECOVERY_THRESHOLD) {
        action = BOOT_CYCLE_RECOVERY;
        streak = 0;
        armed = 0;
    } else if (streak >= BOOT_CYCLE_SETUP_THRESHOLD) {
        action = BOOT_CYCLE_SETUP;
        armed = 1; /* keep counting if the user keeps power cycling */
    } else {
        armed = 1;
    }

    nvs_set_u8(nvs, KEY_BOOT_ARMED, armed);
    nvs_set_u8(nvs, KEY_BOOT_STREAK, streak);
    esp_err_t err = nvs_commit(nvs);
    nvs_close(nvs);
    return err == ESP_OK ? action : BOOT_CYCLE_NONE;
}

void settings_boot_cycle_clear(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NS, NVS_READWRITE, &nvs) != ESP_OK) {
        return;
    }
    uint8_t armed = 0;
    if (nvs_get_u8(nvs, KEY_BOOT_ARMED, &armed) == ESP_OK && armed != 0) {
        nvs_set_u8(nvs, KEY_BOOT_ARMED, 0);
        nvs_set_u8(nvs, KEY_BOOT_STREAK, 0);
        nvs_commit(nvs);
    }
    nvs_close(nvs);
}

esp_err_t settings_clear_credentials(void)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    esp_err_t e1 = nvs_erase_key(nvs, KEY_SSID);
    esp_err_t e2 = nvs_erase_key(nvs, KEY_PASS);
    esp_err_t e3 = nvs_erase_key(nvs, KEY_API);
    esp_err_t commit = nvs_commit(nvs);
    nvs_close(nvs);

    if (e1 != ESP_OK && e1 != ESP_ERR_NVS_NOT_FOUND) {
        return e1;
    }
    if (e2 != ESP_OK && e2 != ESP_ERR_NVS_NOT_FOUND) {
        return e2;
    }
    if (e3 != ESP_OK && e3 != ESP_ERR_NVS_NOT_FOUND) {
        return e3;
    }
    return commit;
}
