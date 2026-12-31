#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "quota_parse.h"

typedef enum {
    QUOTA_API_OK = 0,
    QUOTA_API_NETWORK,
    QUOTA_API_AUTH,
    QUOTA_API_RATE_LIMIT,
    QUOTA_API_SERVER,
    QUOTA_API_PARSE,
} quota_api_result_t;

typedef struct {
    quota_api_result_t result;
    quota_snapshot_t snapshot;
    uint32_t retry_after_s;
    int http_status;
} quota_api_response_t;

const char *quota_api_url(void);
quota_api_result_t quota_api_fetch(const char *api_key, quota_api_response_t *out);
