#include "quota_parse.h"

#include <math.h>
#include <string.h>

#include "cJSON.h"

static const cJSON *object_at(const cJSON *root, const char *name)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, name);
    return cJSON_IsObject(item) ? item : NULL;
}

static const cJSON *slot(const cJSON *root, const cJSON *data, const char *name)
{
    const cJSON *item = object_at(root, name);
    if (item == NULL && data != NULL) {
        item = object_at(data, name);
    }
    return item;
}

static bool number_at(const cJSON *object, const char *name, double *out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(object, name);
    if (!cJSON_IsNumber(item)) {
        return false;
    }
    double value = item->valuedouble;
    if (!isfinite(value)) {
        return false;
    }
    *out = value;
    return true;
}

static bool ratio_remaining(double limit, double requests, double *out)
{
    if (!isfinite(limit) || !isfinite(requests) || limit <= 0.0) {
        return false;
    }
    *out = (limit - requests) / limit * 100.0;
    return true;
}

static bool parse_percent_block(const cJSON *block, double *out)
{
    return number_at(block, "percentRemaining", out);
}

static bool parse_counter_block(const cJSON *block, double *out)
{
    double limit;
    double requests;
    if (!number_at(block, "limit", &limit)) {
        return false;
    }
    if (!number_at(block, "requests", &requests)) {
        requests = 0.0;
    }
    return ratio_remaining(limit, requests, out);
}

static bool parse_rolling_block(const cJSON *block, double *out)
{
    const cJSON *limited = cJSON_GetObjectItemCaseSensitive(block, "limited");
    if (cJSON_IsBool(limited) && cJSON_IsTrue(limited)) {
        *out = 0.0;
        return true;
    }

    double max;
    double remaining;
    if (!number_at(block, "max", &max) || !number_at(block, "remaining", &remaining) || max <= 0.0) {
        return false;
    }
    *out = remaining / max * 100.0;
    return true;
}

int quota_round_remaining(double percent)
{
    if (!isfinite(percent)) {
        return 0;
    }
    if (percent <= 0.0) {
        return 0;
    }
    if (percent >= 100.0) {
        return 100;
    }
    return (int)(percent + 0.5);
}

bool quota_parse_json(const char *json, size_t len, quota_snapshot_t *out)
{
    if (json == NULL || out == NULL) {
        return false;
    }

    memset(out, 0, sizeof(*out));

    cJSON *root = cJSON_ParseWithLength(json, len);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return false;
    }

    const cJSON *data = object_at(root, "data");
    const cJSON *search = slot(root, data, "search");
    const cJSON *hourly = search != NULL ? object_at(search, "hourly") : NULL;
    double search_percent;
    if (hourly != NULL && parse_counter_block(hourly, &search_percent)) {
        out->search_available = true;
        out->search_percent = fmin(100.0, fmax(0.0, search_percent));
        out->search_remaining = quota_round_remaining(out->search_percent);
    }

    double general_percent;
    const cJSON *block;

    block = slot(root, data, "planWeeklyLimit");
    if (block != NULL && parse_percent_block(block, &general_percent)) {
        goto general_found;
    }

    block = slot(root, data, "weeklyTokenLimit");
    if (block != NULL && parse_percent_block(block, &general_percent)) {
        goto general_found;
    }

    block = slot(root, data, "rollingFiveHourLimit");
    if (block != NULL && parse_rolling_block(block, &general_percent)) {
        goto general_found;
    }

    block = slot(root, data, "subscription");
    if (block != NULL && parse_counter_block(block, &general_percent)) {
        goto general_found;
    }

    cJSON_Delete(root);
    return true;

general_found:
    out->general_available = true;
    out->general_percent = fmin(100.0, fmax(0.0, general_percent));
    out->general_remaining = quota_round_remaining(out->general_percent);
    cJSON_Delete(root);
    return true;
}
