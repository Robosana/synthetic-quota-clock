#include "quota_api.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"

#include "settings.h"

#define QUOTA_URL "https://api.synthetic.new/v2/quotas"
#define QUOTA_RESPONSE_MAX 8192
#define QUOTA_HEADER_BUF 1024

static const char *TAG = "quota_api";

typedef struct {
    char *body;
    size_t len;
    size_t cap;
    bool overflow;
    uint32_t retry_after_s;
} fetch_ctx_t;

const char *quota_api_url(void)
{
    return QUOTA_URL;
}

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    fetch_ctx_t *ctx = (fetch_ctx_t *)evt->user_data;
    if (ctx == NULL) {
        return ESP_OK;
    }

    if (evt->event_id == HTTP_EVENT_ON_DATA) {
        if (evt->data == NULL || evt->data_len <= 0) {
            return ESP_OK;
        }
        size_t available = ctx->cap - ctx->len;
        size_t copy = (size_t)evt->data_len;
        if (copy > available) {
            copy = available;
            ctx->overflow = true;
        }
        if (copy > 0) {
            memcpy(ctx->body + ctx->len, evt->data, copy);
            ctx->len += copy;
            ctx->body[ctx->len] = '\0';
        }
    } else if (evt->event_id == HTTP_EVENT_ON_HEADER) {
        if (evt->header_key != NULL && evt->header_value != NULL &&
            strcasecmp(evt->header_key, "Retry-After") == 0) {
            char *end = NULL;
            unsigned long seconds = strtoul(evt->header_value, &end, 10);
            if (end != evt->header_value && seconds <= UINT32_MAX) {
                ctx->retry_after_s = (uint32_t)seconds;
            }
        }
    }
    return ESP_OK;
}

quota_api_result_t quota_api_fetch(const char *api_key, quota_api_response_t *out)
{
    if (out == NULL) {
        return QUOTA_API_NETWORK;
    }
    memset(out, 0, sizeof(*out));
    out->result = QUOTA_API_NETWORK;
    if (api_key == NULL || api_key[0] == '\0') {
        out->result = QUOTA_API_AUTH;
        return out->result;
    }

    fetch_ctx_t ctx = {
        .cap = QUOTA_RESPONSE_MAX,
        .body = calloc(1, QUOTA_RESPONSE_MAX + 1),
    };
    if (ctx.body == NULL) {
        out->result = QUOTA_API_NETWORK;
        return out->result;
    }

    esp_http_client_config_t config = {
        .url = QUOTA_URL,
        .method = HTTP_METHOD_GET,
        .event_handler = http_event_handler,
        .user_data = &ctx,
        .timeout_ms = 15000,
        .buffer_size = QUOTA_HEADER_BUF,
        .buffer_size_tx = 512,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .disable_auto_redirect = true,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        free(ctx.body);
        out->result = QUOTA_API_NETWORK;
        return out->result;
    }

    char auth[SETTINGS_API_KEY_MAX + 16];
    snprintf(auth, sizeof(auth), "Bearer %s", api_key);
    esp_err_t err = esp_http_client_set_header(client, "Authorization", auth);
    if (err == ESP_OK) {
        err = esp_http_client_set_header(client, "Accept", "application/json");
    }
    if (err == ESP_OK) {
        err = esp_http_client_set_header(client, "Accept-Encoding", "identity");
    }
    if (err == ESP_OK) {
        err = esp_http_client_set_header(client, "User-Agent", "synthetic-quota-display/1.0");
    }
    if (err != ESP_OK) {
        memset(auth, 0, sizeof(auth));
        esp_http_client_cleanup(client);
        free(ctx.body);
        out->result = QUOTA_API_NETWORK;
        return out->result;
    }

    err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    memset(auth, 0, sizeof(auth));
    esp_http_client_cleanup(client);

    out->http_status = status;
    out->retry_after_s = ctx.retry_after_s;

    if (err != ESP_OK) {
        ESP_LOGW(TAG, "HTTP request failed: %s", esp_err_to_name(err));
        out->result = QUOTA_API_NETWORK;
        free(ctx.body);
        return out->result;
    }

    if (status == 401 || status == 403) {
        out->result = QUOTA_API_AUTH;
    } else if (status == 429) {
        out->result = QUOTA_API_RATE_LIMIT;
    } else if (status < 200 || status >= 300) {
        ESP_LOGW(TAG, "quota endpoint returned HTTP %d", status);
        out->result = QUOTA_API_SERVER;
    } else if (ctx.overflow) {
        ESP_LOGW(TAG, "quota response exceeded %d bytes", QUOTA_RESPONSE_MAX);
        out->result = QUOTA_API_PARSE;
    } else if (!quota_parse_json(ctx.body, ctx.len, &out->snapshot)) {
        ESP_LOGW(TAG, "quota response was not valid JSON object");
        out->result = QUOTA_API_PARSE;
    } else {
        out->result = QUOTA_API_OK;
    }

    free(ctx.body);
    return out->result;
}
