#pragma once

#include <stdbool.h>

#include "settings.h"

typedef enum {
    SETUP_RESULT_SAVED = 0,
    SETUP_RESULT_TIMEOUT,
    SETUP_RESULT_ERROR,
} setup_result_t;

/* Blocking setup session: starts the WPA2 AP and web form, waits for a save,
 * timeout, or error, then stops the AP and server. `first_boot` disables the
 * inactivity timeout until credentials exist. Credentials saved by the page
 * are loaded into `updated` before return. */
setup_result_t setup_portal_run(bool first_boot, app_settings_t *updated);
