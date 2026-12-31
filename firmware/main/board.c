#include "board.h"
#include <stdlib.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define W 800
#define H 480
#define PIN_BACKLIGHT 2
#define PIN_SDA 19
#define PIN_SCL 20
#define PIN_TOUCH_RST 38

static const char *TAG = "board";
static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_frame_done;
static i2c_master_dev_handle_t s_touch;
static int s_touch_w = W, s_touch_h = H;
static int64_t s_press_start;
static lv_point_t s_press_at, s_last;
static bool s_pressed, s_swallow, s_swallowing;

// ---------- panel ----------
static bool IRAM_ATTR on_frame_done(esp_lcd_panel_handle_t p, const esp_lcd_rgb_panel_event_data_t *e, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_frame_done, &woken);
    return woken == pdTRUE;
}

static void flush(lv_display_t *d, const lv_area_t *area, uint8_t *px)
{
    if (lv_display_flush_is_last(d)) {
        // Both buffers are the panel's own, so this only switches which one is shown.
        esp_lcd_panel_draw_bitmap(s_panel, 0, 0, W, H, px);
        xSemaphoreTake(s_frame_done, 0);
        xSemaphoreTake(s_frame_done, pdMS_TO_TICKS(100));
    }
    lv_display_flush_ready(d);
}

static void panel_init(int pclk_mhz)
{
    const esp_lcd_rgb_panel_config_t cfg = {
        .clk_src = LCD_CLK_SRC_DEFAULT,
        .timings = {
            .pclk_hz = pclk_mhz * 1000 * 1000,
            .h_res = W, .v_res = H,
            .hsync_pulse_width = 4, .hsync_back_porch = 8, .hsync_front_porch = 8,
            .vsync_pulse_width = 4, .vsync_back_porch = 8, .vsync_front_porch = 8,
            .flags.pclk_active_neg = true,
        },
        .data_width = 16,
        .bits_per_pixel = 16,
        .num_fbs = 2,
        .bounce_buffer_size_px = 20 * W,
        .dma_burst_size = 64,
        .hsync_gpio_num = 39, .vsync_gpio_num = 41, .de_gpio_num = 40, .pclk_gpio_num = 42, .disp_gpio_num = -1,
        // Lowest bit first: blue 0-4, green 0-5, red 0-4
        .data_gpio_nums = {8, 3, 46, 9, 1,  5, 6, 7, 15, 16, 4,  45, 48, 47, 21, 14},
        .flags.fb_in_psram = true,
    };
    ESP_ERROR_CHECK(esp_lcd_new_rgb_panel(&cfg, &s_panel));
    const esp_lcd_rgb_panel_event_callbacks_t cb = {.on_frame_buf_complete = on_frame_done};
    ESP_ERROR_CHECK(esp_lcd_rgb_panel_register_event_callbacks(s_panel, &cb, NULL));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
}

// ---------- backlight ----------
static void backlight_init(void)
{
    const ledc_timer_config_t t = {
        .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0, .freq_hz = 1220, .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t c = {
        .gpio_num = PIN_BACKLIGHT, .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0, .timer_sel = LEDC_TIMER_0, .duty = 0,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ESP_ERROR_CHECK(ledc_channel_config(&c));
}

void board_backlight(int percent)
{
    static int last = -1;
    percent = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    if (percent == last) return;
    last = percent;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, percent * 1023 / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

// ---------- touch ----------
static esp_err_t gt_read(uint16_t reg, uint8_t *buf, size_t n)
{
    uint8_t r[2] = {reg >> 8, reg & 0xFF};
    return i2c_master_transmit_receive(s_touch, r, 2, buf, n, 50);
}

static void touch_init(void)
{
    gpio_config_t rst = {.pin_bit_mask = 1ULL << PIN_TOUCH_RST, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&rst);
    gpio_set_level(PIN_TOUCH_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(PIN_TOUCH_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(100));

    i2c_master_bus_handle_t bus;
    const i2c_master_bus_config_t cfg = {
        .i2c_port = I2C_NUM_0, .sda_io_num = PIN_SDA, .scl_io_num = PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7, .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&cfg, &bus));
    // The chip picks one of two addresses at reset, so try both.
    uint8_t addr = i2c_master_probe(bus, 0x5D, 100) == ESP_OK ? 0x5D : i2c_master_probe(bus, 0x14, 100) == ESP_OK ? 0x14 : 0;
    if (!addr) {
        ESP_LOGW(TAG, "No GT911 touch found: this is not the capacitive (C) board. Running without touch.");
        return;
    }
    const i2c_device_config_t dev = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 400000};
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev, &s_touch));
    uint8_t id[4] = {0}, res[4] = {0};
    gt_read(0x8140, id, 4);
    if (gt_read(0x8048, res, 4) == ESP_OK) {  // the range the chip was set up to report
        int w = res[0] | res[1] << 8, h = res[2] | res[3] << 8;
        if (w >= 200 && w <= 4096 && h >= 120 && h <= 4096) s_touch_w = w, s_touch_h = h;
    }
    ESP_LOGI(TAG, "Touch GT%.3s at 0x%02X, range %d x %d", (char *)id, addr, s_touch_w, s_touch_h);
}

static void touch_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    uint8_t st = 0, p[4];
    if (gt_read(0x814E, &st, 1) == ESP_OK && (st & 0x80)) {
        bool down = (st & 0x0F) > 0 && gt_read(0x8150, p, 4) == ESP_OK;
        if (down) {
            int x = (p[0] | p[1] << 8) * W / s_touch_w, y = (p[2] | p[3] << 8) * H / s_touch_h;
            s_last.x = LV_CLAMP(0, x, W - 1);
            s_last.y = LV_CLAMP(0, y, H - 1);
        }
        if (down && !s_pressed) {
            s_press_start = esp_timer_get_time();
            s_press_at = s_last;
            s_swallowing = s_swallow;
        }
        if (down && (abs(s_last.x - s_press_at.x) > 30 || abs(s_last.y - s_press_at.y) > 30)) {
            s_press_start = esp_timer_get_time();
            s_press_at = s_last;
        }
        s_pressed = down;
        const uint8_t clear[3] = {0x81, 0x4E, 0};
        i2c_master_transmit(s_touch, clear, 3, 50);
    }
    if (s_pressed) lv_display_trigger_activity(NULL);
    data->point = s_last;
    data->state = s_pressed && !s_swallowing ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

bool board_touch_held(int seconds) { return s_pressed && esp_timer_get_time() - s_press_start > seconds * 1000000LL; }
void board_swallow_touch(bool on) { s_swallow = on; }

static uint32_t tick_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

void board_init(int pclk_mhz)
{
    backlight_init();
    s_frame_done = xSemaphoreCreateBinary();
    panel_init(pclk_mhz);
    touch_init();

    lv_init();
    lv_tick_set_cb(tick_ms);
    lv_display_t *d = lv_display_create(W, H);
    void *a, *b;
    ESP_ERROR_CHECK(esp_lcd_rgb_panel_get_frame_buffer(s_panel, 2, &a, &b));
    // The panel shows a first, so LVGL starts on b.
    lv_display_set_buffers(d, b, a, W * H * 2, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    if (s_touch) {
        lv_indev_t *t = lv_indev_create();
        lv_indev_set_type(t, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(t, touch_read);
    }
    ESP_LOGI(TAG, "Panel %d x %d at %d MHz, PSRAM free %u KB", W, H, pclk_mhz,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}
