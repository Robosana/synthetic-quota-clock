#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "settings.h"

typedef struct {
    char ssid[33];
    char password[13];
    void *ap_netif;
} wifi_ap_info_t;

esp_err_t wifi_stack_init(void);

/* A station session owns the Wi-Fi driver from open until close. No
 * reconnect or background connection is left behind after close. */
esp_err_t wifi_sta_open(const app_settings_t *settings);
esp_err_t wifi_sta_wait_connected(uint32_t timeout_ms);
void wifi_sta_close(void);
bool wifi_sta_connected(void);
uint8_t wifi_last_disconnect_reason(void);

/* Temporary WPA2 setup access point at 192.168.4.1. */
esp_err_t wifi_ap_open(wifi_ap_info_t *info);
void wifi_ap_close(wifi_ap_info_t *info);
