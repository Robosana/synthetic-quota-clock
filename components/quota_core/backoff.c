#include "backoff.h"

#include <stddef.h>

static uint32_t error_cap_ms(uint32_t interval_ms)
{
    return interval_ms > SCHEDULE_ERROR_CAP_MS ? interval_ms : SCHEDULE_ERROR_CAP_MS;
}

uint32_t schedule_apply_jitter(uint32_t base_ms, int32_t jitter_permille)
{
    if (jitter_permille < -SCHEDULE_JITTER_PERMILLE) {
        jitter_permille = -SCHEDULE_JITTER_PERMILLE;
    }
    if (jitter_permille > SCHEDULE_JITTER_PERMILLE) {
        jitter_permille = SCHEDULE_JITTER_PERMILLE;
    }

    int64_t adjusted = (int64_t)base_ms * (1000 + jitter_permille) / 1000;
    if (adjusted < 1000) {
        return 1000;
    }
    if (adjusted > UINT32_MAX) {
        return UINT32_MAX;
    }
    return (uint32_t)adjusted;
}

uint32_t schedule_error_base_ms(uint32_t interval_ms, uint32_t failure_count)
{
    uint32_t cap = error_cap_ms(interval_ms);
    uint32_t delay = SCHEDULE_ERROR_BASE_MS;
    uint32_t failures = failure_count == 0 ? 1 : failure_count;

    for (uint32_t i = 1; i < failures && delay < cap; i++) {
        if (delay > cap / 2) {
            delay = cap;
            break;
        }
        delay *= 2;
    }
    if (delay > cap) {
        delay = cap;
    }
    return delay;
}

uint32_t schedule_auth_base_ms(uint32_t interval_ms)
{
    return error_cap_ms(interval_ms);
}

uint32_t schedule_retry_after_ms(uint32_t interval_ms, uint32_t retry_after_s)
{
    uint32_t cap = error_cap_ms(interval_ms);
    if (retry_after_s > cap / 1000) {
        return cap;
    }
    uint32_t delay = retry_after_s * 1000u;
    if (delay < 1000u) {
        return 1000u;
    }
    return delay;
}
