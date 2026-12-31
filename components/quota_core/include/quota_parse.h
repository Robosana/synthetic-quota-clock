#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool search_available;
    double search_percent;
    int search_remaining;
    bool general_available;
    double general_percent;
    int general_remaining;
} quota_snapshot_t;

/* Parse a /v2/quotas response. Returns false only when the document is not a
 * usable JSON object; individual missing quota slots are reported through
 * their available flags. */
bool quota_parse_json(const char *json, size_t len, quota_snapshot_t *out);

/* Clamp to 0..100 and round half up. Non-finite values return 0. */
int quota_round_remaining(double percent);
