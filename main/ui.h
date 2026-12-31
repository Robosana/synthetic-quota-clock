#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "quota_parse.h"

typedef enum {
    UI_STATUS_IDLE = 0,
    UI_STATUS_WORKING,
    UI_STATUS_OK,
    UI_STATUS_WARN,
    UI_STATUS_ERROR,
} ui_status_t;

void ui_init(void);
void ui_set_mode_setup(bool setup);
void ui_show_main(void);
void ui_show_connection(const char *title, const char *detail, ui_status_t status);

void ui_set_quota(const quota_snapshot_t *snapshot, bool stale);
void ui_set_status(const char *text, ui_status_t status);
void ui_set_updated(bool valid, time_t when_utc);
void ui_set_interval(uint32_t interval_s);

void ui_show_setup(const char *ssid, const char *password, const char *url);
void ui_show_overlay(const char *text);
void ui_hide_overlay(void);
void ui_shift_burnin(void);
