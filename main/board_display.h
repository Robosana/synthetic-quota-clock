#pragma once

#include <stdint.h>

#define BOARD_LCD_H_RES 240
#define BOARD_LCD_V_RES 240

void board_display_init(void);
void board_set_backlight_percent(uint8_t percent);
void board_display_lock(void);
void board_display_unlock(void);
/* Caller must hold the display lock. Renders pending LVGL updates and waits
 * for the final SPI transfer to complete. */
void board_display_flush_locked(void);
