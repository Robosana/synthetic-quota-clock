#include "setup_portal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#include "ui.h"
#include "wifi.h"

static const char *TAG = "setup_portal";
static const char *SETUP_URL = "http://192.168.4.1";
static const uint32_t FORM_MAX = 2048;
static const int64_t MANUAL_TIMEOUT_US = 10LL * 60 * 1000 * 1000;
static const int64_t BURNIN_INTERVAL_US = 30LL * 60 * 1000 * 1000;

#define BIT_SAVED BIT0
#define BIT_ERASED BIT1

static httpd_handle_t s_server;
static EventGroupHandle_t s_events;
static wifi_ap_info_t s_ap;

typedef struct {
    char ssid[SETTINGS_WIFI_SSID_MAX + 1];
    char password[SETTINGS_WIFI_PASS_MAX + 1];
    char api_key[SETTINGS_API_KEY_MAX + 1];
    bool open_network;
    char interval[8];
} form_t;

static bool interval_is_valid(uint32_t interval_s)
{
    return interval_s == 60 || interval_s == 300 || interval_s == 900 ||
           interval_s == 1800 || interval_s == 3600;
}

static void html_escape(const char *in, char *out, size_t out_len)
{
    size_t used = 0;
    if (out_len == 0) {
        return;
    }
    for (const char *p = in != NULL ? in : ""; *p != '\0' && used + 1 < out_len; p++) {
        const char *replacement = NULL;
        char single[2] = {*p, '\0'};
        switch (*p) {
        case '&':
            replacement = "&amp;";
            break;
        case '<':
            replacement = "&lt;";
            break;
        case '>':
            replacement = "&gt;";
            break;
        case '"':
            replacement = "&quot;";
            break;
        case '\'':
            replacement = "&#39;";
            break;
        default:
            replacement = single;
            break;
        }
        size_t n = strlen(replacement);
        if (used + n + 1 > out_len) {
            break;
        }
        memcpy(out + used, replacement, n);
        used += n;
    }
    out[used] = '\0';
}

static void send_no_store(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Connection", "close");
}

static void send_message_page(httpd_req_t *req, const char *title, const char *message, const char *link)
{
    char escaped_title[128];
    char escaped_message[512];
    html_escape(title, escaped_title, sizeof(escaped_title));
    html_escape(message, escaped_message, sizeof(escaped_message));

    send_no_store(req);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req,
        "<!doctype html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>");
    httpd_resp_sendstr_chunk(req, escaped_title);
    httpd_resp_sendstr_chunk(req,
        "</title><style>body{font-family:system-ui,sans-serif;background:#0b1020;color:#e5e7eb;"
        "max-width:36rem;margin:2rem auto;padding:0 1rem}h1{color:#22d3ee}a{color:#60a5fa}"
        ".card{background:#111827;border:1px solid #374151;border-radius:8px;padding:1rem}</style>"
        "</head><body><h1>");
    httpd_resp_sendstr_chunk(req, escaped_title);
    httpd_resp_sendstr_chunk(req, "</h1><div class=\"card\"><p>");
    httpd_resp_sendstr_chunk(req, escaped_message);
    httpd_resp_sendstr_chunk(req, "</p>");
    if (link != NULL) {
        httpd_resp_sendstr_chunk(req, link);
    }
    httpd_resp_sendstr_chunk(req, "</div></body></html>");
    httpd_resp_sendstr_chunk(req, NULL);
}

static void send_index_page(httpd_req_t *req)
{
    app_settings_t settings;
    settings_load(&settings);
    char escaped_ssid[SETTINGS_WIFI_SSID_MAX * 6 + 1];
    html_escape(settings.wifi_ssid, escaped_ssid, sizeof(escaped_ssid));
    bool has_key = settings_has_api_key(&settings);

    send_no_store(req);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(req,
        "<!doctype html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
        "<title>Synthetic Quota Clock Setup</title>"
        "<style>body{font-family:system-ui,sans-serif;background:#0b1020;color:#e5e7eb;"
        "max-width:32rem;margin:1.5rem auto;padding:0 1rem}h1{color:#22d3ee;font-size:1.4rem}"
        "label{display:block;margin:.8rem 0 .25rem}input,select{width:100%;box-sizing:border-box;"
        "padding:.6rem;border-radius:6px;border:1px solid #374151;background:#030712;color:#fff;"
        "font-size:1rem}button{margin-top:1rem;padding:.7rem 1rem;border-radius:6px;border:0;"
        "background:#0ea5e9;color:#03111a;font-weight:700;font-size:1rem}"
        ".note{color:#9ca3af;font-size:.85rem;margin:.25rem 0 .5rem}"
        ".danger{margin-top:1.5rem;padding-top:1rem;border-top:1px solid #374151}"
        ".danger button{background:#7f1d1d;color:#fecaca}</style></head><body>"
        "<h1>Synthetic Quota Clock</h1>"
        "<form method=\"post\" action=\"/save\" accept-charset=\"utf-8\">"
        "<label for=\"ssid\">Wi-Fi SSID</label>"
        "<input id=\"ssid\" name=\"ssid\" maxlength=\"32\" required value=\"");
    if (escaped_ssid[0] != '\0') {
        httpd_resp_sendstr_chunk(req, escaped_ssid);
    }
    httpd_resp_sendstr_chunk(req,
        "\" autocomplete=\"off\">"
        "<label for=\"password\">Wi-Fi password</label>"
        "<input id=\"password\" type=\"password\" name=\"password\" maxlength=\"63\" "
        "autocomplete=\"new-password\">"
        "<div class=\"note\">Re-enter the Wi-Fi password when saving. Check \"Open network\" "
        "if the Wi-Fi has no password.</div>"
        "<label><input type=\"checkbox\" name=\"open_network\" value=\"1\" style=\"width:auto\"> "
        "Open network (no password)</label>"
        "<label for=\"api_key\">Synthetic API key</label>"
        "<input id=\"api_key\" type=\"password\" name=\"api_key\" maxlength=\"256\" "
        "autocomplete=\"off\" placeholder=\"");
    httpd_resp_sendstr_chunk(req, has_key ? "Leave blank to keep saved key" : "Required");
    httpd_resp_sendstr_chunk(req,
        "\">"
        "<label for=\"interval\">Refresh interval</label>"
        "<select id=\"interval\" name=\"interval\">"
        "<option value=\"60\"");
    if (settings.refresh_interval_s == 60) {
        httpd_resp_sendstr_chunk(req, " selected");
    }
    httpd_resp_sendstr_chunk(req, ">Every 1 minute</option><option value=\"300\"");
    if (settings.refresh_interval_s == 300) {
        httpd_resp_sendstr_chunk(req, " selected");
    }
    httpd_resp_sendstr_chunk(req, ">Every 5 minutes</option><option value=\"900\"");
    if (settings.refresh_interval_s == 900) {
        httpd_resp_sendstr_chunk(req, " selected");
    }
    httpd_resp_sendstr_chunk(req, ">Every 15 minutes</option><option value=\"1800\"");
    if (settings.refresh_interval_s == 1800) {
        httpd_resp_sendstr_chunk(req, " selected");
    }
    httpd_resp_sendstr_chunk(req, ">Every 30 minutes</option><option value=\"3600\"");
    if (settings.refresh_interval_s == 3600) {
        httpd_resp_sendstr_chunk(req, " selected");
    }
    httpd_resp_sendstr_chunk(req,
        ">Every 60 minutes</option></select>"
        "<div class=\"note\">The display polls Synthetic at this interval. Setup mode starts "
        "by itself on first boot and after repeated Wi-Fi or API failures; there are no "
        "buttons on this clock.</div>"
        "<button type=\"submit\">Save and connect</button></form>"
        "<div class=\"danger\"><p class=\"note\">Erase saved Wi-Fi and API credentials and "
        "stay in setup mode.</p>"
        "<form method=\"get\" action=\"/erase\"><button type=\"submit\">Erase credentials</button>"
        "</form></div></body></html>");
    httpd_resp_sendstr_chunk(req, NULL);
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool url_decode(const char *src, size_t src_len, char *out, size_t out_len)
{
    size_t used = 0;
    for (size_t i = 0; i < src_len; i++) {
        char c = src[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%' && i + 2 < src_len) {
            int hi = hex_value(src[i + 1]);
            int lo = hex_value(src[i + 2]);
            if (hi < 0 || lo < 0) {
                return false;
            }
            c = (char)((hi << 4) | lo);
            i += 2;
        }
        if (used + 1 >= out_len) {
            return false;
        }
        out[used++] = c;
    }
    out[used] = '\0';
    return true;
}

static bool form_has(const char *body, const char *key)
{
    size_t key_len = strlen(key);
    const char *p = body;
    while (*p != '\0') {
        const char *end = strchr(p, '&');
        if (end == NULL) {
            end = p + strlen(p);
        }
        const char *eq = memchr(p, '=', (size_t)(end - p));
        if (eq != NULL && (size_t)(eq - p) == key_len && strncmp(p, key, key_len) == 0) {
            return true;
        }
        p = *end == '&' ? end + 1 : end;
    }
    return false;
}

static bool form_get(const char *body, const char *key, char *out, size_t out_len)
{
    size_t key_len = strlen(key);
    const char *p = body;
    while (*p != '\0') {
        const char *end = strchr(p, '&');
        if (end == NULL) {
            end = p + strlen(p);
        }
        const char *eq = memchr(p, '=', (size_t)(end - p));
        if (eq != NULL && (size_t)(eq - p) == key_len && strncmp(p, key, key_len) == 0) {
            return url_decode(eq + 1, (size_t)(end - (eq + 1)), out, out_len);
        }
        p = *end == '&' ? end + 1 : end;
    }
    return false;
}

static bool read_form_body(httpd_req_t *req, char *body, size_t cap)
{
    if (req->content_len == 0 || req->content_len >= cap) {
        return false;
    }
    size_t received = 0;
    while (received < req->content_len) {
        int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (n <= 0) {
            return false;
        }
        received += (size_t)n;
    }
    body[received] = '\0';
    return true;
}

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static esp_err_t handle_root(httpd_req_t *req)
{
    send_index_page(req);
    return ESP_OK;
}

static esp_err_t handle_save(httpd_req_t *req)
{
    char *body = calloc(1, FORM_MAX);
    if (body == NULL) {
        send_message_page(req, "Out of memory", "The setup page could not be processed.", NULL);
        return ESP_ERR_NO_MEM;
    }
    if (!read_form_body(req, body, FORM_MAX)) {
        free(body);
        httpd_resp_set_status(req, "413 Payload Too Large");
        send_message_page(req, "Request too large", "The submitted form was empty or too large.", NULL);
        return ESP_OK;
    }

    form_t form;
    memset(&form, 0, sizeof(form));
    bool ok = form_get(body, "ssid", form.ssid, sizeof(form.ssid));
    ok = ok && form_get(body, "password", form.password, sizeof(form.password));
    char open_buf[8] = {0};
    bool open_present = form_get(body, "open_network", open_buf, sizeof(open_buf));
    form.open_network = open_present && strcmp(open_buf, "1") == 0;
    bool key_field = form_has(body, "api_key");
    bool key_present = form_get(body, "api_key", form.api_key, sizeof(form.api_key));
    bool interval_present = form_get(body, "interval", form.interval, sizeof(form.interval));
    free(body);

    const char *error = NULL;
    if (!ok || form.ssid[0] == '\0' || strlen(form.ssid) > SETTINGS_WIFI_SSID_MAX) {
        error = "Enter a Wi-Fi SSID of 1-32 characters.";
    } else if (!form.open_network && (strlen(form.password) < 8 || strlen(form.password) > SETTINGS_WIFI_PASS_MAX)) {
        error = "Enter an 8-63 character Wi-Fi password, or check Open network.";
    } else if (key_field && !key_present) {
        error = "The Synthetic API key is too long or badly encoded.";
    }

    char *api_key = trim(form.api_key);
    if (error == NULL && key_present && api_key[0] != '\0' && strlen(api_key) > SETTINGS_API_KEY_MAX) {
        error = "The Synthetic API key is too long.";
    }
    if (error == NULL && key_present && api_key[0] != '\0' && strchr(api_key, '\n') != NULL) {
        error = "The API key contains an invalid newline.";
    }

    app_settings_t current;
    settings_load(&current);
    if (error == NULL && (!key_present || api_key[0] == '\0') && !settings_has_api_key(&current)) {
        error = "A Synthetic API key is required for first-time setup.";
    }

    uint32_t interval_s = current.refresh_interval_s;
    if (interval_present) {
        char *end = NULL;
        unsigned long value = strtoul(form.interval, &end, 10);
        if (end == form.interval || *end != '\0' || value > 3600) {
            interval_s = 0;
        } else {
            interval_s = (uint32_t)value;
        }
    }
    if (error == NULL && (!interval_present || !interval_is_valid(interval_s))) {
        error = "Choose a valid refresh interval.";
    }

    if (error != NULL) {
        send_message_page(req, "Check the form",
                          error, "<p><a href=\"/\">Back to setup</a></p>");
        return ESP_OK;
    }

    const char *new_api_key = (key_present && api_key[0] != '\0') ? api_key : NULL;
    esp_err_t err = settings_save_provisioning(form.ssid,
                                               form.open_network ? "" : form.password,
                                               new_api_key, interval_s);
    memset(&form, 0, sizeof(form));
    if (err != ESP_OK) {
        send_message_page(req, "Could not save",
                          "The settings could not be written to flash. Try again.", NULL);
        return ESP_OK;
    }

    send_message_page(req, "Saved",
                      "Settings saved. The setup network is shutting down and the display is "
                      "connecting to Wi-Fi now; its screen shows connection progress and any error. "
                      "You can disconnect from this setup network. If your device still lists it, "
                      "forget that network so it does not keep trying to rejoin.",
                      NULL);
    if (s_events != NULL) {
        xEventGroupSetBits(s_events, BIT_SAVED);
    }
    return ESP_OK;
}

static esp_err_t handle_erase_confirm(httpd_req_t *req)
{
    send_message_page(req, "Erase credentials?",
                      "This removes the saved Wi-Fi SSID/password and Synthetic API key from the clock. "
                      "The refresh interval is kept.",
                      "<form method=\"post\" action=\"/erase\">"
                      "<button type=\"submit\" style=\"margin-top:1rem;padding:.7rem 1rem;border:0;"
                      "border-radius:6px;background:#7f1d1d;color:#fecaca;font-weight:700\">"
                      "Erase credentials</button></form>"
                      "<p><a href=\"/\">Cancel</a></p>");
    return ESP_OK;
}

static esp_err_t handle_erase(httpd_req_t *req)
{
    esp_err_t err = settings_clear_credentials();
    if (err != ESP_OK) {
        send_message_page(req, "Could not erase", "The credentials could not be erased. Try again.", NULL);
        return ESP_OK;
    }
    send_message_page(req, "Credentials erased",
                      "Wi-Fi and API credentials were removed. Reload the setup page to enter new ones.",
                      "<p><a href=\"/\">Back to setup</a></p>");
    if (s_events != NULL) {
        xEventGroupSetBits(s_events, BIT_ERASED);
    }
    return ESP_OK;
}

static esp_err_t handle_favicon(httpd_req_t *req)
{
    httpd_resp_set_status(req, "404 Not Found");
    return httpd_resp_send(req, NULL, 0);
}

static bool register_handlers(void)
{
    static const httpd_uri_t handlers[] = {
        {.uri = "/", .method = HTTP_GET, .handler = handle_root},
        {.uri = "/save", .method = HTTP_POST, .handler = handle_save},
        {.uri = "/erase", .method = HTTP_GET, .handler = handle_erase_confirm},
        {.uri = "/erase", .method = HTTP_POST, .handler = handle_erase},
        {.uri = "/favicon.ico", .method = HTTP_GET, .handler = handle_favicon},
    };
    for (size_t i = 0; i < sizeof(handlers) / sizeof(handlers[0]); i++) {
        esp_err_t err = httpd_register_uri_handler(s_server, &handlers[i]);
        if (err != ESP_OK) {
            return false;
        }
    }
    return true;
}

setup_result_t setup_portal_run(bool first_boot, app_settings_t *updated)
{
    memset(&s_ap, 0, sizeof(s_ap));
    esp_err_t err = wifi_ap_open(&s_ap);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "could not start setup AP: %s", esp_err_to_name(err));
        ui_set_mode_setup(false);
        return SETUP_RESULT_ERROR;
    }

    s_events = xEventGroupCreate();
    if (s_events == NULL) {
        wifi_ap_close(&s_ap);
        return SETUP_RESULT_ERROR;
    }
    xEventGroupClearBits(s_events, BIT_SAVED | BIT_ERASED);

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.stack_size = 8192;
    config.max_uri_handlers = 8;
    config.max_open_sockets = 3; /* LWIP_MAX_SOCKETS (6) minus HTTPD's 3 internal sockets */
    config.lru_purge_enable = true;
    err = httpd_start(&s_server, &config);
    if (err != ESP_OK || !register_handlers()) {
        ESP_LOGE(TAG, "could not start setup web server");
        if (s_server != NULL) {
            httpd_stop(s_server);
            s_server = NULL;
        }
        vEventGroupDelete(s_events);
        s_events = NULL;
        wifi_ap_close(&s_ap);
        ui_set_mode_setup(false);
        return SETUP_RESULT_ERROR;
    }

    ui_set_mode_setup(true);
    ui_show_setup(s_ap.ssid, s_ap.password, SETUP_URL);
    ui_hide_overlay();

    int64_t started_us = esp_timer_get_time();
    int64_t next_shift_us = started_us + BURNIN_INTERVAL_US;
    int64_t overlay_until_us = 0;
    setup_result_t result = SETUP_RESULT_TIMEOUT;
    ESP_LOGI(TAG, "setup portal ready at %s (AP %s)", SETUP_URL, s_ap.ssid);

    for (;;) {
        EventBits_t bits = xEventGroupWaitBits(s_events, BIT_SAVED | BIT_ERASED, pdTRUE, pdFALSE,
                                               pdMS_TO_TICKS(1000));
        int64_t now = esp_timer_get_time();
        if (bits & BIT_SAVED) {
            result = SETUP_RESULT_SAVED;
            break;
        }
        if (bits & BIT_ERASED) {
            ui_show_overlay("Credentials erased");
            overlay_until_us = now + 2 * 1000 * 1000;
            ESP_LOGI(TAG, "credentials erased from setup page");
        }
        if (overlay_until_us > 0 && now >= overlay_until_us) {
            ui_hide_overlay();
            overlay_until_us = 0;
        }
        if (now >= next_shift_us) {
            ui_shift_burnin();
            next_shift_us = now + BURNIN_INTERVAL_US;
        }
        if (!first_boot && now - started_us >= MANUAL_TIMEOUT_US) {
            app_settings_t current;
            settings_load(&current);
            if (settings_has_credentials(&current)) {
                ESP_LOGI(TAG, "setup portal timed out");
                result = SETUP_RESULT_TIMEOUT;
                break;
            }
        }
    }

    /* Give the response page a moment to leave the socket before stopping
     * the server and the access point. */
    ESP_LOGI(TAG, "leaving setup mode; stopping web server and setup AP");
    vTaskDelay(pdMS_TO_TICKS(300));
    httpd_stop(s_server);
    s_server = NULL;
    wifi_ap_close(&s_ap);
    vEventGroupDelete(s_events);
    s_events = NULL;
    ui_hide_overlay();
    ui_set_mode_setup(false);
    ESP_LOGI(TAG, "setup portal and AP stopped");

    if (result == SETUP_RESULT_SAVED && updated != NULL) {
        settings_load(updated);
    }
    return result;
}
