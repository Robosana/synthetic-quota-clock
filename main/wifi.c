#include "wifi.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

static const char *TAG = "wifi";

#define BIT_CONNECTED BIT0
#define BIT_FAILED BIT1

static EventGroupHandle_t s_events;
static esp_netif_t *s_sta_netif;
static bool s_stack_initialized;
static bool s_wifi_active;
static bool s_ap_active;
static bool s_connected;
static uint8_t s_disconnect_reason;
static char s_sta_ssid[33];
static char s_sta_pass[65];

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (!s_wifi_active) {
            return; /* Event from a station session that is already closing. */
        }
        s_connected = false;
        if (event_data != NULL && s_disconnect_reason == 0) {
            const wifi_event_sta_disconnected_t *event = event_data;
            s_disconnect_reason = event->reason;
        }
        if (s_events != NULL) {
            xEventGroupClearBits(s_events, BIT_CONNECTED);
            xEventGroupSetBits(s_events, BIT_FAILED);
        }
        ESP_LOGW(TAG, "station disconnected (reason=%u)", s_disconnect_reason);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        if (!s_wifi_active) {
            return;
        }
        s_connected = true;
        if (s_events != NULL) {
            xEventGroupClearBits(s_events, BIT_FAILED);
            xEventGroupSetBits(s_events, BIT_CONNECTED);
        }
        ESP_LOGI(TAG, "station connected and got IPv4");
    }
}

esp_err_t wifi_stack_init(void)
{
    if (s_stack_initialized) {
        return ESP_OK;
    }

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    s_sta_netif = esp_netif_create_default_wifi_sta();
    if (s_sta_netif == NULL) {
        return ESP_FAIL;
    }

    s_events = xEventGroupCreate();
    if (s_events == NULL) {
        return ESP_ERR_NO_MEM;
    }

    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, NULL);
    if (err != ESP_OK) {
        return err;
    }

    s_stack_initialized = true;
    return ESP_OK;
}

esp_err_t wifi_sta_open(const app_settings_t *settings)
{
    if (!s_stack_initialized || settings == NULL || settings->wifi_ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_ap_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_wifi_active) {
        wifi_sta_close();
    }

    s_connected = false;
    s_disconnect_reason = 0;
    xEventGroupClearBits(s_events, BIT_CONNECTED | BIT_FAILED);

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        goto fail;
    }

    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.sta.ssid, settings->wifi_ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, settings->wifi_password, sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = settings->wifi_password[0] == '\0' ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA_PSK;
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.pmf_cfg.required = false;
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;

    err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err != ESP_OK) {
        goto fail;
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
        goto fail;
    }
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_ps(WIFI_PS_NONE));
    /* Only accept station events once the connect request for this session is
     * about to be issued; teardown events from the previous session are ignored. */
    s_wifi_active = true;
    err = esp_wifi_connect();
    if (err != ESP_OK) {
        goto fail;
    }

    strlcpy(s_sta_ssid, settings->wifi_ssid, sizeof(s_sta_ssid));
    strlcpy(s_sta_pass, settings->wifi_password, sizeof(s_sta_pass));
    return ESP_OK;

fail:
    ESP_LOGE(TAG, "station open failed: %s", esp_err_to_name(err));
    esp_wifi_deinit();
    s_wifi_active = false;
    return err;
}

esp_err_t wifi_sta_wait_connected(uint32_t timeout_ms)
{
    if (!s_wifi_active || s_events == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    EventBits_t bits = xEventGroupWaitBits(s_events, BIT_CONNECTED | BIT_FAILED, pdFALSE, pdFALSE,
                                           pdMS_TO_TICKS(timeout_ms));
    if ((bits & BIT_CONNECTED) && s_connected) {
        return ESP_OK;
    }
    if (bits & BIT_FAILED) {
        return ESP_FAIL;
    }
    if (bits & BIT_CONNECTED) {
        return ESP_FAIL; /* Connected and disconnected again before we ran. */
    }
    return ESP_ERR_TIMEOUT;
}

void wifi_sta_close(void)
{
    if (!s_wifi_active) {
        return;
    }
    ESP_LOGI(TAG, "closing station session and powering down Wi-Fi");
    s_wifi_active = false;
    s_connected = false;
    esp_wifi_disconnect();
    esp_err_t err = esp_wifi_stop();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_STARTED) {
        ESP_LOGW(TAG, "esp_wifi_stop: %s", esp_err_to_name(err));
    }
    err = esp_wifi_deinit();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_deinit: %s", esp_err_to_name(err));
    }
    s_wifi_active = false;
}

bool wifi_sta_connected(void)
{
    return s_connected;
}

uint8_t wifi_last_disconnect_reason(void)
{
    return s_disconnect_reason;
}

static void random_ap_password(char *out, size_t len)
{
    static const char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
    uint8_t bytes[16];
    esp_fill_random(bytes, sizeof(bytes));
    for (size_t i = 0; i < len; i++) {
        out[i] = alphabet[bytes[i % sizeof(bytes)] % (sizeof(alphabet) - 1)];
    }
    out[len] = '\0';
}

esp_err_t wifi_ap_open(wifi_ap_info_t *info)
{
    if (info == NULL || !s_stack_initialized) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_wifi_active) {
        return ESP_ERR_INVALID_STATE;
    }
    memset(info, 0, sizeof(*info));

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(info->ssid, sizeof(info->ssid), "SyntheticQuota-%02X%02X", mac[4], mac[5]);
    random_ap_password(info->password, 10);

    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    if (ap_netif == NULL) {
        return ESP_FAIL;
    }
    info->ap_netif = ap_netif;

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        goto fail;
    }
    s_ap_active = true;
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err != ESP_OK) {
        goto fail;
    }

    wifi_config_t cfg = {0};
    strlcpy((char *)cfg.ap.ssid, info->ssid, sizeof(cfg.ap.ssid));
    cfg.ap.ssid_len = (uint8_t)strlen(info->ssid);
    strlcpy((char *)cfg.ap.password, info->password, sizeof(cfg.ap.password));
    cfg.ap.channel = 1;
    cfg.ap.max_connection = 2;
    cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    cfg.ap.pmf_cfg.required = false;

    err = esp_wifi_set_config(WIFI_IF_AP, &cfg);
    if (err != ESP_OK) {
        goto fail;
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
        goto fail;
    }
    ESP_LOGI(TAG, "setup AP started: %s", info->ssid);
    return ESP_OK;

fail:
    ESP_LOGE(TAG, "setup AP open failed: %s", esp_err_to_name(err));
    if (s_ap_active) {
        esp_wifi_stop();
        esp_wifi_deinit();
        s_ap_active = false;
    }
    esp_netif_destroy_default_wifi(ap_netif);
    info->ap_netif = NULL;
    return err;
}

void wifi_ap_close(wifi_ap_info_t *info)
{
    if (info == NULL) {
        return;
    }
    if (s_ap_active) {
        esp_err_t err = esp_wifi_stop();
        if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_STARTED) {
            ESP_LOGW(TAG, "setup AP stop: %s", esp_err_to_name(err));
        }
        err = esp_wifi_deinit();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "setup AP deinit: %s", esp_err_to_name(err));
        }
        s_ap_active = false;
    }
    if (info->ap_netif != NULL) {
        esp_netif_destroy_default_wifi((esp_netif_t *)info->ap_netif);
        info->ap_netif = NULL;
    }
    ESP_LOGI(TAG, "setup AP stopped");
}
