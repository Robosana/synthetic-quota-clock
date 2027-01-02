/* Minimal Wi-Fi OTA loader for the Smart Weather Clock.
 *
 * The UART link on this board is marginal, so flashing the full display
 * firmware (1.4 MB) over it is painful. This tiny app only brings up an open
 * setup AP and a one-page HTTP server; upload the real firmware.bin to it and
 * it writes the inactive OTA slot and reboots into it. It stores no Wi-Fi or
 * API credentials. */
#include <string.h>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

static const char *TAG = "ota_loader";

static const char *PAGE_HEAD =
    "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>Quota clock OTA loader</title>"
    "<style>body{font-family:system-ui,sans-serif;margin:2em;max-width:32em}"
    "button{padding:.6em 1.2em;font-size:1em}#s{margin-top:1em;white-space:pre-wrap}</style>"
    "</head><body><h2>Quota clock OTA loader</h2>"
    "<p>Select <code>synthetic_quota_clock.bin</code> to install the display firmware.</p>"
    "<input type=\"file\" id=\"f\"><br><br>"
    "<button id=\"b\">Upload and install</button><div id=\"s\"></div>"
    "<script>const b=document.getElementById('b'),f=document.getElementById('f'),"
    "s=document.getElementById('s');b.onclick=async()=>{if(!f.files[0]){s.textContent="
    "'Choose a file first.';return}b.disabled=true;s.textContent='Uploading '"
    "+f.files[0].size+' bytes...';try{const r=await fetch('/ota',{method:'POST',"
    "headers:{'Content-Type':'application/octet-stream'},body:f.files[0]});"
    "s.textContent=await r.text()}catch(e){s.textContent='Upload failed: '+e}"
    "b.disabled=false};</script></body></html>";

static esp_err_t send_page(httpd_req_t *req, const char *status, const char *text)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, text);
}

static esp_err_t handle_root(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, PAGE_HEAD);
}

static esp_err_t handle_ota(httpd_req_t *req)
{
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (part == NULL) {
        return send_page(req, "500 Internal Server Error", "No inactive OTA partition.");
    }
    if (req->content_len == 0 || req->content_len > part->size) {
        return send_page(req, "400 Bad Request",
                         "File is empty or larger than the OTA partition.");
    }

    ESP_LOGI(TAG, "upload %u bytes -> %s", (unsigned)req->content_len, part->label);
    esp_ota_handle_t handle = 0;
    esp_err_t err = esp_ota_begin(part, req->content_len, &handle);
    if (err != ESP_OK) {
        return send_page(req, "500 Internal Server Error", "Could not prepare OTA slot.");
    }

    static uint8_t buf[2048];
    size_t remaining = req->content_len;
    int timeouts = 0;
    while (remaining > 0) {
        size_t want = remaining < sizeof(buf) ? remaining : sizeof(buf);
        int n = httpd_req_recv(req, (char *)buf, want);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > 12) {
                n = 0;
            } else {
                continue;
            }
        }
        if (n <= 0) {
            esp_ota_abort(handle);
            return send_page(req, "400 Bad Request", "Upload interrupted.");
        }
        timeouts = 0;
        err = esp_ota_write(handle, buf, (size_t)n);
        if (err != ESP_OK) {
            esp_ota_abort(handle);
            return send_page(req, "500 Internal Server Error", "Flash write failed.");
        }
        remaining -= (size_t)n;
    }

    err = esp_ota_end(handle);
    if (err != ESP_OK) {
        return send_page(req, "400 Bad Request", "Not a valid firmware image for this clock.");
    }
    err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) {
        return send_page(req, "500 Internal Server Error", "Could not select boot slot.");
    }
    ESP_LOGI(TAG, "image verified, booting %s", part->label);
    send_page(req, "200 OK", "Firmware written and verified. Rebooting now.");
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    return ESP_OK;
}

static bool register_handlers(httpd_handle_t server)
{
    static const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = handle_root},
        {.uri = "/ota", .method = HTTP_POST, .handler = handle_ota},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        if (httpd_register_uri_handler(server, &uris[i]) != ESP_OK) {
            return false;
        }
    }
    return true;
}

static esp_err_t start_ap(void)
{
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    if (ap_netif == NULL) {
        return ESP_FAIL;
    }

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    wifi_config_t cfg = {0};
    snprintf((char *)cfg.ap.ssid, sizeof(cfg.ap.ssid), "SyntheticQuota-%02X%02X",
             mac[4], mac[5]);
    cfg.ap.ssid_len = (uint8_t)strlen((char *)cfg.ap.ssid);
    cfg.ap.channel = 1;
    cfg.ap.max_connection = 2;
    cfg.ap.authmode = WIFI_AUTH_OPEN;

    err = esp_wifi_set_config(WIFI_IF_AP, &cfg);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "AP %s open at http://192.168.4.1/", (char *)cfg.ap.ssid);
    return ESP_OK;
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    /* Confirm this loader as a good image so the bootloader does not roll back. */
    esp_ota_mark_app_valid_cancel_rollback();

    if (start_ap() != ESP_OK) {
        ESP_LOGE(TAG, "failed to start setup AP");
        return;
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.lru_purge_enable = true;
    cfg.max_open_sockets = 2;
    cfg.max_uri_handlers = 4;
    httpd_handle_t server = NULL;
    if (httpd_start(&server, &cfg) != ESP_OK || !register_handlers(server)) {
        ESP_LOGE(TAG, "failed to start HTTP server");
    }
}
