#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef enum {
    POWER_WAKE_TIMER = 0,
    POWER_WAKE_ERROR = 1,
    POWER_WAKE_NO_SLEEP = 2,
} power_wake_t;

esp_err_t power_init(void);

/* Sleep until deadline_us (esp_timer monotonic time). LVGL access is quiesced
 * around the sleep and resumes before return. This board has no buttons, so the
 * only wake source is the timer. */
power_wake_t power_sleep_until(uint64_t deadline_us);
