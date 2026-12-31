#include "board_display.h"

#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_commands.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lvgl_port.h"
#include "esp_log.h"

static const char *TAG = "board";

#define LCD_HOST SPI2_HOST
/* Smart Weather Clock (ESP32-C2 / ESP8684) display wiring. */
#define PIN_SCLK 4
#define PIN_MOSI 6
#define PIN_DC 5
#define PIN_RST 1
#define PIN_BL 18
/* CS is hardwired to GND on the PCB; there is no GPIO for it. */
#define LCD_CS_GPIO -1
#define LCD_PCLK_HZ (40 * 1000 * 1000)
#define LCD_DRAW_LINES 8

#define BL_LEDC_MODE LEDC_LOW_SPEED_MODE
#define BL_LEDC_TIMER LEDC_TIMER_0
#define BL_LEDC_CHANNEL LEDC_CHANNEL_0
#define BL_LEDC_RES LEDC_TIMER_10_BIT
#define BL_MAX_DUTY ((1u << 10) - 1u)

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_io;

static void backlight_init(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = BL_LEDC_MODE,
        .duty_resolution = BL_LEDC_RES,
        .timer_num = BL_LEDC_TIMER,
        .freq_hz = 5000,
        /* ESP32-C2 has no RC_FAST LEDC clock; XTAL keeps the PWM alive while
         * the CPU is in light sleep (LEDC_SLEEP_MODE_KEEP_ALIVE below). */
        .clk_cfg = LEDC_USE_XTAL_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    ledc_channel_config_t channel = {
        .gpio_num = PIN_BL,
        .speed_mode = BL_LEDC_MODE,
        .channel = BL_LEDC_CHANNEL,
        .timer_sel = BL_LEDC_TIMER,
        .duty = BL_MAX_DUTY, /* backlight is active-low: max duty = off */
        .hpoint = 0,
        .sleep_mode = LEDC_SLEEP_MODE_KEEP_ALIVE,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&channel));
}

void board_set_backlight_percent(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    uint32_t on_duty = (BL_MAX_DUTY * percent + 50) / 100;
    /* GPIO18 drives an active-low backlight on this board. */
    uint32_t duty = BL_MAX_DUTY - on_duty;
    ESP_ERROR_CHECK_WITHOUT_ABORT(ledc_set_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL, duty));
    ESP_ERROR_CHECK_WITHOUT_ABORT(ledc_update_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL));
}

void board_display_lock(void)
{
    lvgl_port_lock(0);
}

void board_display_unlock(void)
{
    lvgl_port_unlock();
}

void board_display_flush_locked(void)
{
    /* Draw pending invalidations synchronously. Without this, the main task
     * can enter light sleep while the LVGL task still has an unrendered view. */
    lv_refr_now(NULL);
    if (s_io != NULL) {
        /* LCD tx_param waits for every queued SPI transaction to finish before
         * sending a harmless NOP. This waits for the final DMA chunk without a
         * timing-based delay. */
        esp_err_t err = esp_lcd_panel_io_tx_param(s_io, LCD_CMD_NOP, NULL, 0);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "display flush completion wait failed: %s", esp_err_to_name(err));
        }
    }
}

void board_display_init(void)
{
    backlight_init();
    board_set_backlight_percent(0);

    spi_bus_config_t bus = {
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = BOARD_LCD_H_RES * LCD_DRAW_LINES * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = LCD_CS_GPIO,
        .dc_gpio_num = PIN_DC,
        .spi_mode = 3,
        .pclk_hz = LCD_PCLK_HZ,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_cfg, &s_io));

    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(s_io, &panel_cfg, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&lvgl_cfg));

    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = s_io,
        .panel_handle = s_panel,
        .buffer_size = BOARD_LCD_H_RES * LCD_DRAW_LINES,
        .double_buffer = false,
        .hres = BOARD_LCD_H_RES,
        .vres = BOARD_LCD_V_RES,
        .monochrome = false,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .rotation = {
            .swap_xy = false,
            .mirror_x = false,
            .mirror_y = false,
        },
        .flags = {
            .buff_dma = true,
            .buff_spiram = false,
            .swap_bytes = true,
        },
    };
    if (lvgl_port_add_disp(&display_cfg) == NULL) {
        ESP_LOGE(TAG, "failed to add LVGL display");
        abort();
    }

    /* User chose an always-visible screen; keep it dim to reduce glare and
     * backlight wear. The clock is USB-C powered, not battery powered. */
    board_set_backlight_percent(18);
    ESP_LOGI(TAG, "ST7789V 240x240 display initialized");
}
