/* Wi-Fi stage-1 flasher and factory recovery agent for the Smart Weather Clock.
 *
 * Mode 1 (initial stage-1): installed into the stock app1 slot via the stock
 * firmware's unauthenticated /update_ota. It accepts the real firmware raw at
 * 0x260000 (the final ota_1 slot, safely outside its own flash range), copies
 * its own image to the new factory recovery slot at 0x20000, writes otadata
 * selecting ota_1, and finally writes the new partition table. On reboot the
 * stock bootloader boots the real firmware from ota_1.
 *
 * Mode 2 (factory recovery): booted by the bootloader whenever otadata is
 * erased or the selected OTA images are invalid. It serves an open AP and can
 * install firmware into either OTA slot, select a boot slot, or reboot back to
 * factory. Both HTTP (port 80, with fallbacks) and the independent QFLASH UDP
 * service (port 6969) are available.
 *
 * It never stores Wi-Fi or API credentials. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_flash.h"
#include "esp_http_server.h"
#include "esp_image_format.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "qflash.h"

#define SECTOR_SIZE 4096u

/* Final layout (see ../partitions.csv). */
#define NEW_FACTORY_OFFSET 0x20000u
#define NEW_FACTORY_SIZE 0xc0000u
#define NEW_OTA0_OFFSET 0xe0000u
#define NEW_OTA0_SIZE 0x180000u
#define NEW_OTA1_OFFSET 0x260000u
#define NEW_OTA1_SIZE 0x180000u
#define NEW_OTADATA_OFFSET 0x10000u
#define NEW_OTADATA_SIZE 0x2000u
#define NEW_PT_OFFSET 0x8000u
#define NEW_PT_LEN 0xc00u

extern const uint8_t partition_table_bin_start[] asm("_binary_partition_table_bin_start");
extern const uint8_t partition_table_bin_end[] asm("_binary_partition_table_bin_end");
extern const uint8_t ota_data_bin_start[] asm("_binary_ota_data_bin_start");
extern const uint8_t ota_data_bin_end[] asm("_binary_ota_data_bin_end");

static bool s_factory_mode;
static uint16_t s_http_port;
static uint8_t s_http_buf[SECTOR_SIZE] __attribute__((aligned(4)));

static const char *PAGE =
    "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>Quota clock recovery</title>"
    "<style>body{font-family:system-ui,sans-serif;margin:2em;max-width:32em}"
    "button{padding:.6em 1.2em;font-size:1em}#s{margin-top:1em;white-space:pre-wrap}</style>"
    "</head><body><h2>Quota clock recovery</h2>"
    "<p>Select <code>synthetic_quota_clock.bin</code> to install the display firmware.</p>"
    "<input type=\"file\" id=\"f\"><br><br>"
    "<button id=\"b\">Upload and install firmware</button><div id=\"s\"></div>"
    "<script>const b=document.getElementById('b'),f=document.getElementById('f'),"
    "s=document.getElementById('s');b.onclick=async()=>{if(!f.files[0]){s.textContent="
    "'Choose a file first.';return}b.disabled=true;s.textContent='Uploading '"
    "+f.files[0].size+' bytes...';try{const r=await fetch('/install',{method:'POST',"
    "headers:{'Content-Type':'application/octet-stream'},body:f.files[0]});"
    "s.textContent=await r.text()}catch(e){s.textContent='Upload failed: '+e}"
    "b.disabled=false};</script></body></html>";

typedef struct {
    bool active;
    bool factory_mode;
    size_t total;
    size_t received;
    size_t flushed;
    const esp_partition_t *ota_part;
    esp_ota_handle_t ota_handle;
    uint8_t sector[SECTOR_SIZE] __attribute__((aligned(4)));
    size_t sector_fill;
} installer_t;

static installer_t s_inst;

static esp_err_t send_text(httpd_req_t *req, const char *status, const char *text)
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
    return httpd_resp_sendstr(req, PAGE);
}

static esp_err_t handle_status_http(httpd_req_t *req)
{
    char status[160];
    const esp_partition_t *run = esp_ota_get_running_partition();
    snprintf(status, sizeof(status), "mode=%s http=%u running=%s",
             s_factory_mode ? "factory-recovery" : "stage1", (unsigned)s_http_port,
             run != NULL ? run->label : "?");
    return send_text(req, "200 OK", status);
}

static int recv_exact(httpd_req_t *req, uint8_t *dst, size_t len)
{
    size_t got = 0;
    int timeouts = 0;
    while (got < len) {
        int n = httpd_req_recv(req, (char *)dst + got, len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > 12) {
                return -1;
            }
            continue;
        }
        if (n <= 0) {
            return -1;
        }
        timeouts = 0;
        got += (size_t)n;
    }
    return 0;
}

static esp_err_t write_asset_verify(uint32_t addr, const uint8_t *data, size_t len)
{
    uint32_t erase_len = (uint32_t)((len + SECTOR_SIZE - 1) & ~(SECTOR_SIZE - 1));
    esp_err_t err = esp_flash_erase_region(NULL, addr, erase_len);
    if (err != ESP_OK) {
        return err;
    }
    /* The embedded assets live in flash DROM. esp_flash_write() disables the
     * flash cache, so the source buffer must be copied to DRAM first. */
    static uint8_t s_asset_buf[SECTOR_SIZE] __attribute__((aligned(4)));
    for (size_t off = 0; off < len; off += SECTOR_SIZE) {
        size_t chunk = len - off < SECTOR_SIZE ? len - off : SECTOR_SIZE;
        memcpy(s_asset_buf, data + off, chunk);
        err = esp_flash_write(NULL, s_asset_buf, addr + (uint32_t)off, (uint32_t)chunk);
        if (err != ESP_OK) {
            return err;
        }
    }
    uint8_t check[256];
    for (size_t off = 0; off < len; off += sizeof(check)) {
        size_t chunk = len - off < sizeof(check) ? len - off : sizeof(check);
        err = esp_flash_read(NULL, check, addr + (uint32_t)off, (uint32_t)chunk);
        if (err != ESP_OK) {
            return err;
        }
        if (memcmp(check, data + off, chunk) != 0) {
            return ESP_ERR_INVALID_CRC;
        }
    }
    return ESP_OK;
}

static esp_err_t copy_flash_image(uint32_t src, size_t len, uint32_t dst, size_t dst_size)
{
    if (len == 0 || len > dst_size) {
        return ESP_ERR_INVALID_SIZE;
    }
    size_t erase_len = (len + SECTOR_SIZE - 1) & ~(SECTOR_SIZE - 1);
    esp_err_t err = esp_flash_erase_region(NULL, dst, (uint32_t)erase_len);
    if (err != ESP_OK) {
        return err;
    }
    for (size_t off = 0; off < len; off += SECTOR_SIZE) {
        size_t chunk = len - off < SECTOR_SIZE ? len - off : SECTOR_SIZE;
        err = esp_flash_read(NULL, s_inst.sector, src + (uint32_t)off, (uint32_t)chunk);
        if (err != ESP_OK) {
            return err;
        }
        if (chunk < SECTOR_SIZE) {
            memset(s_inst.sector + chunk, 0xFF, SECTOR_SIZE - chunk);
        }
        err = esp_flash_write(NULL, s_inst.sector, dst + (uint32_t)off, SECTOR_SIZE);
        if (err != ESP_OK) {
            return err;
        }
    }
    esp_partition_pos_t pos = {.offset = dst, .size = (uint32_t)dst_size};
    static esp_image_metadata_t meta;
    return esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &pos, &meta);
}

static esp_err_t stage1_flush_sector(void)
{
    if (s_inst.sector_fill == 0) {
        return ESP_OK;
    }
    if (s_inst.sector_fill < SECTOR_SIZE) {
        memset(s_inst.sector + s_inst.sector_fill, 0xFF, SECTOR_SIZE - s_inst.sector_fill);
    }
    esp_err_t err = esp_flash_write(NULL, s_inst.sector,
                                    NEW_OTA1_OFFSET + (uint32_t)s_inst.flushed, SECTOR_SIZE);
    if (err == ESP_OK) {
        s_inst.flushed += SECTOR_SIZE;
    }
    s_inst.sector_fill = 0;
    return err;
}

static esp_err_t installer_begin(size_t size, int slot, char *err, size_t err_len)
{
    if (s_inst.active) {
        snprintf(err, err_len, "installer busy");
        return ESP_ERR_INVALID_STATE;
    }
    if (size < 64 || size > NEW_OTA1_SIZE) {
        snprintf(err, err_len, "file is empty or too large");
        return ESP_ERR_INVALID_SIZE;
    }
    memset(&s_inst, 0, sizeof(s_inst));

    if (s_factory_mode) {
        if (slot != -1 && slot != 0 && slot != 1) {
            snprintf(err, err_len, "slot must be 0, 1, or auto");
            return ESP_ERR_INVALID_ARG;
        }
        const esp_partition_t *ota0 = esp_partition_find_first(
            ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
        const esp_partition_t *ota1 = esp_partition_find_first(
            ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);
        if (ota0 == NULL || ota1 == NULL) {
            snprintf(err, err_len, "OTA partitions not found");
            return ESP_ERR_NOT_FOUND;
        }
        const esp_partition_t *part = NULL;
        if (slot == 0) {
            part = ota0;
        } else if (slot == 1) {
            part = ota1;
        } else {
            const esp_partition_t *boot = esp_ota_get_boot_partition();
            if (boot != NULL && boot->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) {
                part = ota1;
            } else if (boot != NULL && boot->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) {
                part = ota0;
            } else {
                part = ota0;
            }
        }
        if (size > part->size) {
            snprintf(err, err_len, "image too large for %s", part->label);
            return ESP_ERR_INVALID_SIZE;
        }
        esp_err_t e = esp_ota_begin(part, size, &s_inst.ota_handle);
        if (e != ESP_OK) {
            snprintf(err, err_len, "ota begin failed");
            return e;
        }
        s_inst.ota_part = part;
        s_inst.factory_mode = true;
        s_inst.total = size;
        s_inst.active = true;
        return ESP_OK;
    }

    if (slot != -1 && slot != 1) {
        snprintf(err, err_len, "initial stage can only install to ota_1");
        return ESP_ERR_INVALID_ARG;
    }
    size_t erase_len = (size + SECTOR_SIZE - 1) & ~(SECTOR_SIZE - 1);
    esp_err_t e = esp_flash_erase_region(NULL, NEW_OTA1_OFFSET, (uint32_t)erase_len);
    if (e != ESP_OK) {
        snprintf(err, err_len, "flash erase failed");
        return e;
    }
    s_inst.factory_mode = false;
    s_inst.total = size;
    s_inst.active = true;
    return ESP_OK;
}

static esp_err_t installer_write(const uint8_t *data, size_t len)
{
    if (!s_inst.active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_inst.received + len > s_inst.total) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (s_inst.factory_mode) {
        esp_err_t err = esp_ota_write(s_inst.ota_handle, data, len);
        if (err != ESP_OK) {
            return err;
        }
        s_inst.received += len;
        return ESP_OK;
    }

    size_t off = 0;
    while (off < len) {
        size_t space = SECTOR_SIZE - s_inst.sector_fill;
        size_t n = len - off < space ? len - off : space;
        memcpy(s_inst.sector + s_inst.sector_fill, data + off, n);
        s_inst.sector_fill += n;
        off += n;
        if (s_inst.sector_fill == SECTOR_SIZE) {
            esp_err_t err = stage1_flush_sector();
            if (err != ESP_OK) {
                return err;
            }
        }
    }
    s_inst.received += len;
    return ESP_OK;
}

static void installer_reset(void)
{
    s_inst.active = false;
    s_inst.total = 0;
    s_inst.received = 0;
    s_inst.flushed = 0;
    s_inst.sector_fill = 0;
    s_inst.ota_part = NULL;
    s_inst.ota_handle = 0;
}

static esp_err_t installer_finish(bool *reboot, char *msg, size_t msg_len)
{
    *reboot = false;
    if (!s_inst.active) {
        snprintf(msg, msg_len, "no upload in progress");
        return ESP_ERR_INVALID_STATE;
    }
    if (s_inst.received != s_inst.total) {
        snprintf(msg, msg_len, "upload incomplete");
        installer_reset();
        return ESP_ERR_INVALID_SIZE;
    }

    if (s_inst.factory_mode) {
        esp_err_t err = esp_ota_end(s_inst.ota_handle);
        if (err != ESP_OK) {
            snprintf(msg, msg_len, "firmware verification failed");
            installer_reset();
            return err;
        }
        err = esp_ota_set_boot_partition(s_inst.ota_part);
        if (err != ESP_OK) {
            snprintf(msg, msg_len, "could not select boot slot");
            installer_reset();
            return err;
        }
        snprintf(msg, msg_len, "firmware verified for %s; rebooting", s_inst.ota_part->label);
        *reboot = true;
        installer_reset();
        return ESP_OK;
    }

    esp_err_t err = stage1_flush_sector();
    if (err != ESP_OK) {
        snprintf(msg, msg_len, "flash write failed");
        installer_reset();
        return err;
    }

    esp_partition_pos_t target = {.offset = NEW_OTA1_OFFSET, .size = NEW_OTA1_SIZE};
    static esp_image_metadata_t target_meta;
    err = esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &target, &target_meta);
    if (err != ESP_OK) {
        snprintf(msg, msg_len, "firmware verification failed; boot layout unchanged");
        installer_reset();
        return err;
    }

    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running == NULL) {
        snprintf(msg, msg_len, "cannot locate running recovery image");
        installer_reset();
        return ESP_ERR_NOT_FOUND;
    }
    esp_partition_pos_t run_pos = {.offset = running->address, .size = running->size};
    static esp_image_metadata_t run_meta;
    err = esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &run_pos, &run_meta);
    if (err != ESP_OK || run_meta.image_len == 0 || run_meta.image_len > NEW_FACTORY_SIZE) {
        snprintf(msg, msg_len, "recovery image verification failed");
        installer_reset();
        return err != ESP_OK ? err : ESP_ERR_INVALID_SIZE;
    }
    err = copy_flash_image(running->address, run_meta.image_len,
                           NEW_FACTORY_OFFSET, NEW_FACTORY_SIZE);
    if (err != ESP_OK) {
        snprintf(msg, msg_len, "could not save factory recovery image; nothing switched");
        installer_reset();
        return err;
    }

    size_t pt_len = (size_t)(partition_table_bin_end - partition_table_bin_start);
    size_t ota_len = (size_t)(ota_data_bin_end - ota_data_bin_start);
    if (pt_len != NEW_PT_LEN || ota_len != NEW_OTADATA_SIZE) {
        snprintf(msg, msg_len, "bad embedded flash assets");
        installer_reset();
        return ESP_ERR_INVALID_STATE;
    }
    err = write_asset_verify(NEW_OTADATA_OFFSET, ota_data_bin_start, ota_len);
    if (err != ESP_OK) {
        snprintf(msg, msg_len, "could not write otadata");
        installer_reset();
        return err;
    }
    err = write_asset_verify(NEW_PT_OFFSET, partition_table_bin_start, pt_len);
    if (err != ESP_OK) {
        snprintf(msg, msg_len, "could not write partition table");
        installer_reset();
        return err;
    }

    snprintf(msg, msg_len, "firmware installed and recovery saved; rebooting");
    *reboot = true;
    installer_reset();
    return ESP_OK;
}

static void installer_abort(void)
{
    if (!s_inst.active) {
        return;
    }
    if (s_inst.factory_mode && s_inst.ota_handle != 0) {
        esp_ota_abort(s_inst.ota_handle);
    }
    installer_reset();
}

static esp_err_t handle_install(httpd_req_t *req)
{
    const size_t total = req->content_len;
    if (total < 64 || total > NEW_OTA1_SIZE) {
        return send_text(req, "400 Bad Request",
                         "File is empty or too large for the target app slot.");
    }

    size_t first = total < SECTOR_SIZE ? total : SECTOR_SIZE;
    if (recv_exact(req, s_http_buf, first) != 0) {
        return send_text(req, "400 Bad Request", "Upload interrupted.");
    }
    if (s_http_buf[0] != 0xE9 || (s_http_buf[12] | (s_http_buf[13] << 8)) != 0x000C) {
        return send_text(req, "400 Bad Request",
                         "Not an ESP32-C2 firmware image (bad magic or chip id).");
    }

    char err[128] = {0};
    esp_err_t e = installer_begin(total, -1, err, sizeof(err));
    if (e != ESP_OK) {
        return send_text(req, "400 Bad Request", err[0] ? err : "Could not start install.");
    }
    e = installer_write(s_http_buf, first);
    if (e != ESP_OK) {
        installer_abort();
        return send_text(req, "500 Internal Server Error", "Flash write failed.");
    }

    size_t remaining = total - first;
    while (remaining > 0) {
        size_t want = remaining < SECTOR_SIZE ? remaining : SECTOR_SIZE;
        if (recv_exact(req, s_http_buf, want) != 0) {
            installer_abort();
            return send_text(req, "400 Bad Request", "Upload interrupted.");
        }
        e = installer_write(s_http_buf, want);
        if (e != ESP_OK) {
            installer_abort();
            return send_text(req, "500 Internal Server Error", "Flash write failed.");
        }
        remaining -= want;
    }

    bool reboot = false;
    char msg[160] = {0};
    e = installer_finish(&reboot, msg, sizeof(msg));
    if (e != ESP_OK) {
        return send_text(req, "400 Bad Request", msg[0] ? msg : "Install failed.");
    }
    send_text(req, "200 OK", msg);
    if (reboot) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    }
    return ESP_OK;
}

static bool register_handlers(httpd_handle_t server)
{
    static const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = handle_root},
        {.uri = "/status", .method = HTTP_GET, .handler = handle_status_http},
        {.uri = "/install", .method = HTTP_POST, .handler = handle_install},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        if (httpd_register_uri_handler(server, &uris[i]) != ESP_OK) {
            return false;
        }
    }
    return true;
}

static httpd_handle_t start_http(uint16_t *port_out)
{
    static const uint16_t candidates[] = {80, 8080, 8081};
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
        cfg.server_port = candidates[i];
        cfg.stack_size = 8192;
        cfg.recv_wait_timeout = 10;
        cfg.lru_purge_enable = true;
        cfg.max_uri_handlers = 4;
        cfg.max_open_sockets = 2; /* LWIP_MAX_SOCKETS is 12 */
        httpd_handle_t server = NULL;
        if (httpd_start(&server, &cfg) == ESP_OK) {
            if (register_handlers(server)) {
                *port_out = candidates[i];
                return server;
            }
            httpd_stop(server);
        }
    }
    return NULL;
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
    snprintf((char *)cfg.ap.ssid, sizeof(cfg.ap.ssid), "SyntheticQuota-Recovery-%02X%02X",
             mac[4], mac[5]);
    cfg.ap.ssid_len = (uint8_t)strlen((char *)cfg.ap.ssid);
    cfg.ap.channel = 1;
    cfg.ap.max_connection = 2;
    cfg.ap.authmode = WIFI_AUTH_OPEN;

    err = esp_wifi_set_config(WIFI_IF_AP, &cfg);
    if (err != ESP_OK) {
        return err;
    }
    return esp_wifi_start();
}

static void qf_status(char *out, size_t out_len)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    snprintf(out, out_len, "mode=%s http=%u running=%s",
             s_factory_mode ? "factory-recovery" : "stage1", (unsigned)s_http_port,
             run != NULL ? run->label : "?");
}

static bool qf_recover(char *out, size_t out_len)
{
    snprintf(out, out_len, "already in factory recovery");
    return false;
}

static bool qf_boot_slot(int slot, char *out, size_t out_len)
{
    if (!s_factory_mode) {
        snprintf(out, out_len, "initial stage has not switched layout yet");
        return false;
    }
    if (slot != 0 && slot != 1) {
        snprintf(out, out_len, "slot must be 0 or 1");
        return false;
    }
    esp_partition_subtype_t subtype = slot == 0 ? ESP_PARTITION_SUBTYPE_APP_OTA_0
                                                : ESP_PARTITION_SUBTYPE_APP_OTA_1;
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, subtype, NULL);
    if (part == NULL) {
        snprintf(out, out_len, "slot not found");
        return false;
    }
    esp_err_t err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) {
        snprintf(out, out_len, "slot %d rejected: %s", slot, esp_err_to_name(err));
        return false;
    }
    snprintf(out, out_len, "booting ota_%d", slot);
    return true;
}

static const qflash_ops_t s_qf_ops = {
    .status = qf_status,
    .recover = qf_recover,
    .boot_slot = qf_boot_slot,
    .upload_begin = installer_begin,
    .upload_write = installer_write,
    .upload_finish = installer_finish,
    .upload_abort = installer_abort,
};

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    const esp_partition_t *run = esp_ota_get_running_partition();
    s_factory_mode = run != NULL && run->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY;
    if (s_factory_mode) {
        /* Coming from factory recovery starts a clean slate for the main app. */
        nvs_handle_t h;
        if (nvs_open("appcfg", NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_u8(h, "boot_arm", 0);
            nvs_set_u8(h, "boot_streak", 0);
            nvs_commit(h);
            nvs_close(h);
        }
        if (nvs_open("recguard", NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_u8(h, "tries", 0);
            nvs_commit(h);
            nvs_close(h);
        }
    } else {
        /* Confirm this initial loader as a good image so rollback does not fire. */
        esp_ota_mark_app_valid_cancel_rollback();
    }

    while (start_ap() != ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(5000));
    }

    bool qf_ok = qflash_start(&s_qf_ops) == ESP_OK;
    httpd_handle_t server = start_http(&s_http_port);
    while (!qf_ok && server == NULL) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        if (!qf_ok) {
            qf_ok = qflash_start(&s_qf_ops) == ESP_OK;
        }
        if (server == NULL) {
            server = start_http(&s_http_port);
        }
    }

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10000));
    }
}
