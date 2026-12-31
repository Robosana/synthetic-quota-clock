#pragma once

#include <stdint.h>

#define SCHEDULE_ERROR_BASE_MS (60u * 1000u)
#define SCHEDULE_ERROR_CAP_MS (30u * 60u * 1000u)
#define SCHEDULE_JITTER_PERMILLE 100 /* +/- 10% */

/* Apply a signed per-mille jitter to base_ms. Result is clamp to >= 1000 ms. */
uint32_t schedule_apply_jitter(uint32_t base_ms, int32_t jitter_permille);

/* Base delay before a retry after failure_count consecutive failures (>= 1).
 * 60 s, 120 s, 240 s ... capped at max(30 min, interval_ms). */
uint32_t schedule_error_base_ms(uint32_t interval_ms, uint32_t failure_count);

/* Backoff delay after authentication failure: max(30 min, interval_ms). */
uint32_t schedule_auth_base_ms(uint32_t interval_ms);

/* Retry-After seconds, if any, still bounded by the normal error cap. */
uint32_t schedule_retry_after_ms(uint32_t interval_ms, uint32_t retry_after_s);
