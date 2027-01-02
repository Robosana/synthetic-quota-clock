#pragma once

#include "esp_err.h"

/* Boot-loop guard: increment a counter early in boot; the app calls
 * recovery_mark_healthy() once it is actually running. If the clock resets
 * RECOVERY_BOOT_GUARD_LIMIT times without becoming healthy, boot into the
 * factory recovery partition by erasing otadata. */
void recovery_boot_guard_check(void);
void recovery_mark_healthy(void);

/* Erase the otadata partition so the bootloader falls back to the factory
 * recovery firmware on the next reset. Does not reset by itself. */
esp_err_t recovery_prepare_factory_boot(void);

/* Erase otadata and restart immediately. Does not return on success. */
void recovery_reboot_to_factory(void);
