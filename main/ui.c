#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "board_display.h"
#include "esp_log.h"
#include "lvgl.h"

static const char *TAG = "ui";

#define CONTENT_W 232
#define CONTENT_H 232
#define BASE_X 4
#define BASE_Y 4

static lv_obj_t *s_root;
static lv_obj_t *s_main_view;
static lv_obj_t *s_connection_view;
static lv_obj_t *s_setup_view;
static lv_obj_t *s_overlay;
static lv_obj_t *s_overlay_label;

static lv_obj_t *s_connection_title;
static lv_obj_t *s_connection_detail;

static lv_obj_t *s_status_label;
static lv_obj_t *s_search_value;
static lv_obj_t *s_general_value;
static lv_obj_t *s_search_bar;
static lv_obj_t *s_general_bar;
static lv_obj_t *s_updated_label;
static lv_obj_t *s_interval_label;

static lv_obj_t *s_setup_ssid;
static lv_obj_t *s_setup_pass;
static lv_obj_t *s_setup_url;

static const uint32_t COLOR_BG = 0x05070a;
static const uint32_t COLOR_PANEL = 0x111827;
static const uint32_t COLOR_BORDER = 0x374151;
static const uint32_t COLOR_MUTED = 0x9ca3af;
static const uint32_t COLOR_TEXT = 0xe5e7eb;
static const uint32_t COLOR_CYAN = 0x22d3ee;
static const uint32_t COLOR_BLUE = 0x60a5fa;
static const uint32_t COLOR_GREEN = 0x4ade80;
static const uint32_t COLOR_AMBER = 0xfbbf24;
static const uint32_t COLOR_RED = 0xf87171;

static const int32_t s_shift_offsets[][2] = {
    {0, 0}, {3, 0}, {3, 3}, {0, 3}, {2, 2}, {0, 2},
};
static size_t s_shift_index;

static void make_plain(lv_obj_t *obj)
{
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_radius(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_scrollable(obj, false);
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                            uint32_t color, int x, int y, int width, bool right_align)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_pos(label, x, y);
    if (width > 0) {
        lv_obj_set_width(label, width);
    }
    if (right_align) {
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
    }
    return label;
}

static uint32_t quota_color(int remaining)
{
    if (remaining >= 50) {
        return COLOR_GREEN;
    }
    if (remaining >= 20) {
        return COLOR_AMBER;
    }
    return COLOR_RED;
}

static uint32_t status_color(ui_status_t status)
{
    switch (status) {
    case UI_STATUS_WORKING:
        return COLOR_BLUE;
    case UI_STATUS_OK:
        return COLOR_GREEN;
    case UI_STATUS_WARN:
        return COLOR_AMBER;
    case UI_STATUS_ERROR:
        return COLOR_RED;
    case UI_STATUS_IDLE:
    default:
        return COLOR_MUTED;
    }
}

static void init_bar(lv_obj_t *bar, int x, int y)
{
    lv_obj_set_pos(bar, x, y);
    lv_obj_set_size(bar, CONTENT_W, 8);
    lv_bar_set_range(bar, 0, 100);
    lv_bar_set_mode(bar, LV_BAR_MODE_NORMAL);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x1f2937), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, 4, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(COLOR_GREEN), LV_PART_INDICATOR);
    lv_obj_set_style_radius(bar, 4, LV_PART_INDICATOR);
}

static void build_main_view(lv_obj_t *parent)
{
    s_main_view = lv_obj_create(parent);
    make_plain(s_main_view);
    lv_obj_set_size(s_main_view, CONTENT_W, CONTENT_H);
    lv_obj_set_pos(s_main_view, 0, 0);

    lv_obj_t *brand_label =
        make_label(s_main_view, "SYNTHETIC", &lv_font_montserrat_14, COLOR_CYAN, 0, 0, 110, false);
    lv_label_set_long_mode(brand_label, LV_LABEL_LONG_MODE_CLIP);

    s_status_label = make_label(s_main_view, "BOOT", &lv_font_montserrat_14, COLOR_MUTED,
                                110, 0, 122, true);

    make_label(s_main_view, "GENERAL", &lv_font_montserrat_16, COLOR_CYAN, 0, 44, 90, false);
    s_general_value = make_label(s_main_view, "--/100", &lv_font_montserrat_32, COLOR_MUTED,
                                 88, 24, 144, true);
    s_general_bar = lv_bar_create(s_main_view);
    init_bar(s_general_bar, 0, 84);

    make_label(s_main_view, "SEARCH", &lv_font_montserrat_16, COLOR_BLUE, 0, 116, 90, false);
    s_search_value = make_label(s_main_view, "--/100", &lv_font_montserrat_32, COLOR_MUTED,
                                88, 96, 144, true);
    s_search_bar = lv_bar_create(s_main_view);
    init_bar(s_search_bar, 0, 156);

    s_updated_label = make_label(s_main_view, "Not updated", &lv_font_montserrat_12, COLOR_MUTED,
                                 0, 196, 150, false);
    s_interval_label = make_label(s_main_view, "Every 5 min", &lv_font_montserrat_12, COLOR_MUTED,
                                  150, 196, 82, true);
}

static void build_connection_view(lv_obj_t *parent)
{
    s_connection_view = lv_obj_create(parent);
    make_plain(s_connection_view);
    lv_obj_set_size(s_connection_view, CONTENT_W, CONTENT_H);
    lv_obj_set_pos(s_connection_view, 0, 0);
    lv_obj_set_hidden(s_connection_view, true);

    make_label(s_connection_view, "SYNTHETIC", &lv_font_montserrat_14, COLOR_CYAN, 0, 0, 0, false);
    s_connection_title = make_label(s_connection_view, "CONNECTING", &lv_font_montserrat_28,
                                    COLOR_BLUE, 0, 44, CONTENT_W, false);
    lv_obj_set_width(s_connection_title, CONTENT_W);
    lv_label_set_long_mode(s_connection_title, LV_LABEL_LONG_WRAP);
    s_connection_detail = make_label(s_connection_view, "", &lv_font_montserrat_16,
                                     COLOR_TEXT, 0, 100, CONTENT_W, false);
    lv_obj_set_width(s_connection_detail, CONTENT_W);
    lv_label_set_long_mode(s_connection_detail, LV_LABEL_LONG_WRAP);
    make_label(s_connection_view, "Setup AP after repeated failures", &lv_font_montserrat_12,
               COLOR_MUTED, 0, 214, CONTENT_W, false);
}

static void build_setup_view(lv_obj_t *parent)
{
    s_setup_view = lv_obj_create(parent);
    make_plain(s_setup_view);
    lv_obj_set_size(s_setup_view, CONTENT_W, CONTENT_H);
    lv_obj_set_pos(s_setup_view, 0, 0);
    lv_obj_set_hidden(s_setup_view, true);

    make_label(s_setup_view, "SETUP MODE", &lv_font_montserrat_16, COLOR_CYAN, 0, 0, 0, false);
    make_label(s_setup_view, "Join this Wi-Fi network:", &lv_font_montserrat_12, COLOR_MUTED,
               0, 30, 0, false);
    s_setup_ssid = make_label(s_setup_view, "", &lv_font_montserrat_16, COLOR_TEXT, 0, 48, 0, false);
    s_setup_pass = make_label(s_setup_view, "", &lv_font_montserrat_14, COLOR_TEXT, 0, 78, 0, false);
    s_setup_url = make_label(s_setup_view, "", &lv_font_montserrat_16, COLOR_BLUE, 0, 110, 0, false);
    make_label(s_setup_view, "Then open it in a browser.", &lv_font_montserrat_12, COLOR_MUTED,
               0, 140, 0, false);
    make_label(s_setup_view, "No buttons on this clock:", &lv_font_montserrat_12, COLOR_MUTED,
               0, 180, 0, false);
    make_label(s_setup_view, "setup: 3 failed joins or 2 replugs.", &lv_font_montserrat_12,
               COLOR_MUTED, 0, 195, 0, false);
    make_label(s_setup_view, "Erase credentials from the page.", &lv_font_montserrat_12, COLOR_MUTED,
               0, 210, 0, false);
}

static void build_overlay(lv_obj_t *parent)
{
    s_overlay = lv_obj_create(parent);
    lv_obj_set_size(s_overlay, 200, 28);
    lv_obj_set_pos(s_overlay, 16, 102);
    lv_obj_set_style_bg_color(s_overlay, lv_color_hex(COLOR_PANEL), 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_overlay, lv_color_hex(COLOR_BORDER), 0);
    lv_obj_set_style_border_width(s_overlay, 1, 0);
    lv_obj_set_style_radius(s_overlay, 4, 0);
    lv_obj_set_style_pad_all(s_overlay, 2, 0);
    lv_obj_set_scrollable(s_overlay, false);

    s_overlay_label = lv_label_create(s_overlay);
    lv_obj_set_style_text_font(s_overlay_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_overlay_label, lv_color_hex(COLOR_TEXT), 0);
    lv_obj_center(s_overlay_label);
    lv_obj_set_hidden(s_overlay, true);
}

void ui_init(void)
{
    board_display_lock();
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_hex(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);

    s_root = lv_obj_create(screen);
    make_plain(s_root);
    lv_obj_set_size(s_root, CONTENT_W, CONTENT_H);
    lv_obj_set_pos(s_root, BASE_X, BASE_Y);
    lv_obj_set_scrollable(s_root, false);

    build_main_view(s_root);
    build_connection_view(s_root);
    build_setup_view(s_root);
    build_overlay(s_root);
    s_shift_index = 0;
    board_display_unlock();
}

void ui_set_mode_setup(bool setup)
{
    board_display_lock();
    if (setup) {
        lv_obj_set_hidden(s_main_view, true);
        lv_obj_set_hidden(s_connection_view, true);
        lv_obj_set_hidden(s_setup_view, false);
    } else {
        lv_obj_set_hidden(s_setup_view, true);
        lv_obj_set_hidden(s_connection_view, true);
        lv_obj_set_hidden(s_main_view, false);
    }
    board_display_unlock();
}

void ui_show_main(void)
{
    board_display_lock();
    lv_obj_set_hidden(s_setup_view, true);
    lv_obj_set_hidden(s_connection_view, true);
    lv_obj_set_hidden(s_main_view, false);
    board_display_unlock();
}

void ui_show_connection(const char *title, const char *detail, ui_status_t status)
{
    board_display_lock();
    lv_label_set_text(s_connection_title, title != NULL ? title : "");
    lv_obj_set_style_text_color(s_connection_title, lv_color_hex(status_color(status)), 0);
    lv_label_set_text(s_connection_detail, detail != NULL ? detail : "");
    lv_obj_set_hidden(s_main_view, true);
    lv_obj_set_hidden(s_setup_view, true);
    lv_obj_set_hidden(s_connection_view, false);
    board_display_unlock();
    ESP_LOGI(TAG, "connection view: %s | %s", title != NULL ? title : "",
             detail != NULL ? detail : "");
}

void ui_set_quota(const quota_snapshot_t *snapshot, bool stale)
{
    int search = 0;
    int general = 0;
    bool has_search = snapshot != NULL && snapshot->search_available;
    bool has_general = snapshot != NULL && snapshot->general_available;
    if (has_search) {
        search = snapshot->search_remaining;
    }
    if (has_general) {
        general = snapshot->general_remaining;
    }

    board_display_lock();
    if (has_search) {
        lv_label_set_text_fmt(s_search_value, "%d/100", search);
        lv_obj_set_style_text_color(s_search_value, lv_color_hex(quota_color(search)), 0);
        lv_bar_set_value(s_search_bar, search, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s_search_bar, lv_color_hex(quota_color(search)), LV_PART_INDICATOR);
    } else {
        lv_label_set_text(s_search_value, "--/100");
        lv_obj_set_style_text_color(s_search_value, lv_color_hex(COLOR_MUTED), 0);
        lv_bar_set_value(s_search_bar, 0, LV_ANIM_OFF);
    }

    if (has_general) {
        lv_label_set_text_fmt(s_general_value, "%d/100", general);
        lv_obj_set_style_text_color(s_general_value, lv_color_hex(quota_color(general)), 0);
        lv_bar_set_value(s_general_bar, general, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s_general_bar, lv_color_hex(quota_color(general)), LV_PART_INDICATOR);
    } else {
        lv_label_set_text(s_general_value, "--/100");
        lv_obj_set_style_text_color(s_general_value, lv_color_hex(COLOR_MUTED), 0);
        lv_bar_set_value(s_general_bar, 0, LV_ANIM_OFF);
    }

    lv_opa_t opa = stale ? LV_OPA_60 : LV_OPA_COVER;
    lv_obj_set_style_opa(s_search_value, opa, 0);
    lv_obj_set_style_opa(s_general_value, opa, 0);
    lv_obj_set_style_opa(s_search_bar, opa, 0);
    lv_obj_set_style_opa(s_general_bar, opa, 0);
    board_display_unlock();
}

void ui_set_status(const char *text, ui_status_t status)
{
    uint32_t color = status_color(status);
    board_display_lock();
    lv_label_set_text(s_status_label, text != NULL ? text : "");
    lv_obj_set_style_text_color(s_status_label, lv_color_hex(color), 0);
    board_display_unlock();
}

void ui_set_updated(bool valid, time_t when_utc)
{
    char text[40];
    if (!valid) {
        strlcpy(text, "Not updated", sizeof(text));
    } else {
        struct tm tm_utc;
        gmtime_r(&when_utc, &tm_utc);
        snprintf(text, sizeof(text), "Updated %02d:%02d UTC", tm_utc.tm_hour, tm_utc.tm_min);
    }
    board_display_lock();
    lv_label_set_text(s_updated_label, text);
    board_display_unlock();
}

void ui_set_interval(uint32_t interval_s)
{
    unsigned minutes = (interval_s + 30u) / 60u;
    if (minutes == 0) {
        minutes = 1;
    }
    board_display_lock();
    lv_label_set_text_fmt(s_interval_label, "Every %u min", minutes);
    board_display_unlock();
}

void ui_show_setup(const char *ssid, const char *password, const char *url)
{
    board_display_lock();
    lv_label_set_text_fmt(s_setup_ssid, "%s", ssid != NULL ? ssid : "");
    lv_label_set_text_fmt(s_setup_pass, "Password: %s", password != NULL ? password : "");
    lv_label_set_text_fmt(s_setup_url, "Open %s", url != NULL ? url : "http://192.168.4.1");
    board_display_unlock();
}

void ui_show_overlay(const char *text)
{
    board_display_lock();
    lv_label_set_text(s_overlay_label, text != NULL ? text : "");
    lv_obj_set_hidden(s_overlay, false);
    lv_obj_move_foreground(s_overlay);
    board_display_unlock();
}

void ui_hide_overlay(void)
{
    board_display_lock();
    lv_obj_set_hidden(s_overlay, true);
    board_display_unlock();
}

void ui_shift_burnin(void)
{
    s_shift_index = (s_shift_index + 1) % (sizeof(s_shift_offsets) / sizeof(s_shift_offsets[0]));
    int x = BASE_X + s_shift_offsets[s_shift_index][0];
    int y = BASE_Y + s_shift_offsets[s_shift_index][1];
    board_display_lock();
    lv_obj_set_pos(s_root, x, y);
    board_display_unlock();
    ESP_LOGI(TAG, "burn-in shift to %d,%d", x, y);
}
