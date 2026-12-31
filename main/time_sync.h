#pragma once

#include <stdbool.h>
#include <time.h>

#include "esp_err.h"

void time_sync_reset_status(void);
bool time_sync_is_valid(void);
bool time_sync_due(void);
esp_err_t time_sync_run(void);
time_t time_sync_last_success(void);
