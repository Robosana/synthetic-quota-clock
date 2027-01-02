#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define SETTINGS_DEFAULT_INTERVAL_S 300u
#define SETTINGS_MIN_INTERVAL_S 60u
#define SETTINGS_MAX_INTERVAL_S 3600u
#define SETTINGS_WIFI_SSID_MAX 32
#define SETTINGS_WIFI_PASS_MAX 63
#define SETTINGS_API_KEY_MAX 256
#define BOOT_CYCLE_SETUP_THRESHOLD 2u
#define BOOT_CYCLE_RECOVERY_THRESHOLD 4u

typedef enum {
    BOOT_CYCLE_NONE = 0,
    BOOT_CYCLE_SETUP,
    BOOT_CYCLE_RECOVERY,
} boot_cycle_action_t;

typedef struct {
    char wifi_ssid[SETTINGS_WIFI_SSID_MAX + 1];
    char wifi_password[SETTINGS_WIFI_PASS_MAX + 1];
    char api_key[SETTINGS_API_KEY_MAX + 1];
    uint32_t refresh_interval_s;
} app_settings_t;

esp_err_t settings_init(void);
esp_err_t settings_load(app_settings_t *out);
bool settings_has_credentials(const app_settings_t *settings);
bool settings_has_api_key(const app_settings_t *settings);

esp_err_t settings_save_wifi(const char *ssid, const char *password);
esp_err_t settings_save_api_key(const char *api_key);
esp_err_t settings_save_interval(uint32_t interval_s);
/* Persist Wi-Fi, optional API key (NULL keeps the saved key), and refresh
 * interval in one NVS handle and commit. */
esp_err_t settings_save_provisioning(const char *ssid, const char *password,
                                     const char *api_key, uint32_t interval_s);
esp_err_t settings_clear_credentials(void);

/* Track power cycles shorter than 10 seconds. Once the streak reaches
 * BOOT_CYCLE_SETUP_THRESHOLD it returns SETUP (the buttonless way to force
 * setup mode); if the cycling continues to BOOT_CYCLE_RECOVERY_THRESHOLD it
 * returns RECOVERY to reboot into the factory recovery partition. */
boot_cycle_action_t settings_boot_cycle_check(void);
/* Called after 10 seconds of uptime to disarm the boot-cycle counter. */
void settings_boot_cycle_clear(void);
