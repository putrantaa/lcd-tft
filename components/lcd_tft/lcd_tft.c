/*
 * Simple SPI TFT LCD driver (ILI9488 / ILI9341 / ST7789) built on top of ESP-IDF esp_lcd.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_dev.h"
#if CONFIG_LCD_TFT_CONTROLLER_ST7789
#include "esp_lcd_panel_st7789.h"
#elif CONFIG_LCD_TFT_CONTROLLER_ILI9341 || CONFIG_LCD_TFT_CONTROLLER_ILI9488
#include "esp_lcd_ili9341.h"
#endif
#if CONFIG_LCD_TFT_TOUCH_ENABLED
#include "esp_lcd_touch_xpt2046.h"
#endif
#include "lcd_tft.h"
#include "lcd_tft_font.h"

static const char *TAG = "lcd_tft";

#if CONFIG_LCD_TFT_SPI_HOST_SPI3
#define LCD_TFT_HOST       SPI3_HOST
#define LCD_TFT_TOUCH_HOST SPI2_HOST
#else
#define LCD_TFT_HOST       SPI2_HOST
#define LCD_TFT_TOUCH_HOST SPI3_HOST
#endif

#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
// ILI9488 over 4-wire SPI requires 18-bit RGB666 (3 bytes per pixel)
#define LCD_TFT_BPP             18
#define LCD_TFT_BYTES_PER_PIXEL 3
#else
#define LCD_TFT_BPP             16
#define LCD_TFT_BYTES_PER_PIXEL 2
#endif

#define LCD_TFT_H_RES         CONFIG_LCD_TFT_H_RES
#define LCD_TFT_V_RES         CONFIG_LCD_TFT_V_RES
#define LCD_TFT_BUF_LINES     16      // rows rendered per SPI transfer
#define LCD_TFT_TRANS_TIMEOUT pdMS_TO_TICKS(1000)

static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;
static uint8_t *s_buf;                  // DMA-capable line buffer
static SemaphoreHandle_t s_lock;        // protects s_buf and the panel
static SemaphoreHandle_t s_trans_done;  // given from ISR when a color transfer finishes
#if CONFIG_LCD_TFT_TOUCH_ENABLED
static esp_lcd_panel_io_handle_t s_tp_io;
static esp_lcd_touch_handle_t s_tp;
#endif

#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
/* ILI9488 SPI initialization sequence (18-bit RGB666 mode) */
static const ili9341_lcd_init_cmd_t s_ili9488_init_cmds[] = {
    {0xE0, (uint8_t[]){0x00, 0x03, 0x09, 0x08, 0x16, 0x0A, 0x3F, 0x78,
                       0x4C, 0x09, 0x0A, 0x08, 0x16, 0x1A, 0x0F}, 15, 0},
    {0xE1, (uint8_t[]){0x00, 0x16, 0x19, 0x03, 0x0F, 0x05, 0x32, 0x45,
                       0x46, 0x04, 0x0E, 0x0D, 0x35, 0x37, 0x0F}, 15, 0},
    {0xC0, (uint8_t[]){0x17, 0x15}, 2, 0},
    {0xC1, (uint8_t[]){0x41}, 1, 0},
    {0xC5, (uint8_t[]){0x00, 0x12, 0x80}, 3, 0},
    {0x3A, (uint8_t[]){0x66}, 1, 0}, // Interface Pixel Format: 18-bit RGB666
    {0xB0, (uint8_t[]){0x00}, 1, 0}, // Interface Mode Control
    {0xB1, (uint8_t[]){0xA0}, 1, 0}, // Frame Rate Control
    {0xB4, (uint8_t[]){0x02}, 1, 0}, // Display Inversion Control
    {0xB6, (uint8_t[]){0x02, 0x02, 0x3B}, 3, 0}, // Display Function Control
    {0xB7, (uint8_t[]){0xC6}, 1, 0}, // Entry Mode Set
    {0xF7, (uint8_t[]){0xA9, 0x51, 0x2C, 0x82}, 4, 0}, // Adjust Control 3
    {0x11, (uint8_t[]){0x00}, 0, 120}, // Sleep Out
    {0x29, (uint8_t[]){0x00}, 0, 50},  // Display ON
};

static const ili9341_vendor_config_t s_ili9488_vendor_config = {
    .init_cmds = s_ili9488_init_cmds,
    .init_cmds_size = sizeof(s_ili9488_init_cmds) / sizeof(s_ili9488_init_cmds[0]),
};
#endif

static bool lcd_tft_on_color_trans_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata,
                                        void *user_ctx)
{
    (void)io;
    (void)edata;
    (void)user_ctx;
    BaseType_t hp_task_woken = pdFALSE;
    xSemaphoreGiveFromISR(s_trans_done, &hp_task_woken);
    return hp_task_woken == pdTRUE;
}

esp_err_t lcd_tft_init(void)
{
    ESP_RETURN_ON_FALSE(s_panel == NULL, ESP_ERR_INVALID_STATE, TAG, "already initialized");

    s_lock = xSemaphoreCreateMutex();
    s_trans_done = xSemaphoreCreateBinary();
    ESP_RETURN_ON_FALSE(s_lock && s_trans_done, ESP_ERR_NO_MEM, TAG, "no mem for semaphores");

#if CONFIG_LCD_TFT_PIN_BL >= 0
    gpio_config_t bk_gpio_config = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << CONFIG_LCD_TFT_PIN_BL,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&bk_gpio_config), TAG, "backlight gpio config failed");
    gpio_set_level(CONFIG_LCD_TFT_PIN_BL, !CONFIG_LCD_TFT_BL_ON_LEVEL);
#endif

#if CONFIG_LCD_TFT_TOUCH_ENABLED
    // Keep touch controller deselected (T_CS pulled HIGH) before SPI bus and LCD init
    // without claiming the pin as GPIO output (avoids spi_common conflict warning)
    gpio_set_pull_mode(CONFIG_LCD_TFT_TOUCH_PIN_CS, GPIO_PULLUP_ONLY);
#endif

    ESP_LOGI(TAG, "Initialize SPI bus");
    const size_t buf_bytes = LCD_TFT_H_RES * LCD_TFT_BUF_LINES * LCD_TFT_BYTES_PER_PIXEL;
    spi_bus_config_t buscfg = {
        .sclk_io_num = CONFIG_LCD_TFT_PIN_SCLK,
        .mosi_io_num = CONFIG_LCD_TFT_PIN_MOSI,
        .miso_io_num = CONFIG_LCD_TFT_PIN_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = buf_bytes,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_TFT_HOST, &buscfg, SPI_DMA_CH_AUTO), TAG, "spi bus init failed");

    ESP_LOGI(TAG, "Install panel IO");
    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = CONFIG_LCD_TFT_PIN_DC,
        .cs_gpio_num = CONFIG_LCD_TFT_PIN_CS,
        .pclk_hz = CONFIG_LCD_TFT_PIXEL_CLOCK_MHZ * 1000 * 1000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
        .on_color_trans_done = lcd_tft_on_color_trans_done,
        .user_ctx = NULL,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_TFT_HOST, &io_config, &s_io),
                        TAG, "new panel io failed");

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = CONFIG_LCD_TFT_PIN_RST,
#if CONFIG_LCD_TFT_BGR_ORDER
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
#else
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
#endif
        .bits_per_pixel = LCD_TFT_BPP,
#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
        .vendor_config = (void *)&s_ili9488_vendor_config,
#endif
    };
#if CONFIG_LCD_TFT_CONTROLLER_ST7789
    ESP_LOGI(TAG, "Install ST7789 panel driver");
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(s_io, &panel_config, &s_panel), TAG, "new st7789 panel failed");
#elif CONFIG_LCD_TFT_CONTROLLER_ILI9341
    ESP_LOGI(TAG, "Install ILI9341 panel driver");
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ili9341(s_io, &panel_config, &s_panel), TAG, "new ili9341 panel failed");
#elif CONFIG_LCD_TFT_CONTROLLER_ILI9488
    ESP_LOGI(TAG, "Install ILI9488 panel driver (18-bit RGB666)");
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ili9341(s_io, &panel_config, &s_panel), TAG, "new ili9488 panel failed");
#endif

    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "panel reset failed");
    vTaskDelay(pdMS_TO_TICKS(120)); // Wait >= 120ms after reset before sending commands
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "panel init failed");

#if CONFIG_LCD_TFT_INVERT_COLOR
    const bool invert_color = true;
#else
    const bool invert_color = false;
#endif
#if CONFIG_LCD_TFT_SWAP_XY
    const bool swap_xy = true;
#else
    const bool swap_xy = false;
#endif
#if CONFIG_LCD_TFT_MIRROR_X
    const bool mirror_x = true;
#else
    const bool mirror_x = false;
#endif
#if CONFIG_LCD_TFT_MIRROR_Y
    const bool mirror_y = true;
#else
    const bool mirror_y = false;
#endif
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(s_panel, invert_color), TAG, "invert failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(s_panel, swap_xy), TAG, "swap xy failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel, mirror_x, mirror_y), TAG, "mirror failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel, CONFIG_LCD_TFT_X_GAP, CONFIG_LCD_TFT_Y_GAP), TAG, "gap failed");

    s_buf = spi_bus_dma_memory_alloc(LCD_TFT_HOST, buf_bytes, 0);
    ESP_RETURN_ON_FALSE(s_buf, ESP_ERR_NO_MEM, TAG, "no mem for draw buffer");

    // Clear RAM before switching the display on to avoid showing garbage
    ESP_RETURN_ON_ERROR(lcd_tft_fill_screen(LCD_TFT_COLOR_BLACK), TAG, "clear failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "display on failed");

#if CONFIG_LCD_TFT_PIN_BL >= 0
    gpio_set_level(CONFIG_LCD_TFT_PIN_BL, CONFIG_LCD_TFT_BL_ON_LEVEL);
#endif
    ESP_LOGI(TAG, "LCD ready (%dx%d)", LCD_TFT_H_RES, LCD_TFT_V_RES);
    return ESP_OK;
}

int lcd_tft_width(void)
{
    return LCD_TFT_H_RES;
}

int lcd_tft_height(void)
{
    return LCD_TFT_V_RES;
}

esp_lcd_panel_handle_t lcd_tft_get_panel(void)
{
    return s_panel;
}

esp_lcd_panel_io_handle_t lcd_tft_get_io(void)
{
    return s_io;
}

esp_err_t lcd_tft_restore_io_cb(void)
{
    ESP_RETURN_ON_FALSE(s_io != NULL, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    const esp_lcd_panel_io_callbacks_t cbs = {
        .on_color_trans_done = lcd_tft_on_color_trans_done,
    };
    return esp_lcd_panel_io_register_event_callbacks(s_io, &cbs, NULL);
}

int lcd_tft_text_width(const char *text, uint8_t scale)
{
    if (!text || scale == 0) {
        return 0;
    }
    return (int)strlen(text) * LCD_TFT_FONT_W * scale;
}

static inline const uint8_t *glyph_of(char c)
{
    if (c < LCD_TFT_FONT_FIRST_CHAR || c > LCD_TFT_FONT_LAST_CHAR) {
        c = '?';
    }
    return lcd_tft_font5x7[c - LCD_TFT_FONT_FIRST_CHAR];
}

/*
 * Paint the rectangle (x, y, w, h) with @p bg and render @p text inside it,
 * the text's left edge being @p text_x pixels from the rectangle's left edge.
 * The rectangle is clipped to the screen. Caller must hold s_lock.
 */
static esp_err_t render_box(int x, int y, int w, int h, int text_x, const char *text, uint8_t scale,
                            uint16_t fg, uint16_t bg)
{
    ESP_RETURN_ON_FALSE(s_panel && s_buf, ESP_ERR_INVALID_STATE, TAG, "not initialized");

    // Clip to screen
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > LCD_TFT_H_RES ? LCD_TFT_H_RES : (x + w);
    int y1 = (y + h) > LCD_TFT_V_RES ? LCD_TFT_V_RES : (y + h);
    if (x0 >= x1 || y0 >= y1) {
        return ESP_OK;
    }

    const size_t len = text ? strlen(text) : 0;
    const int cell_w = LCD_TFT_FONT_W * (scale ? scale : 1);
    const int cw = x1 - x0;
    const int max_rows = (LCD_TFT_H_RES * LCD_TFT_BUF_LINES) / cw;
    const int step_rows = max_rows > 0 ? max_rows : 1;

#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
    const uint8_t fg_r = (uint8_t)((fg >> 8) & 0xF8);
    const uint8_t fg_g = (uint8_t)((fg >> 3) & 0xFC);
    const uint8_t fg_b = (uint8_t)((fg << 3) & 0xF8);
    const uint8_t bg_r = (uint8_t)((bg >> 8) & 0xF8);
    const uint8_t bg_g = (uint8_t)((bg >> 3) & 0xFC);
    const uint8_t bg_b = (uint8_t)((bg << 3) & 0xF8);
#else
    // SPI sends MSB first, RGB565 must arrive high byte first
    const uint16_t fg_s = (uint16_t)((fg >> 8) | (fg << 8));
    const uint16_t bg_s = (uint16_t)((bg >> 8) | (bg << 8));
#endif

    for (int sy = y0; sy < y1; sy += step_rows) {
        const int rows = (y1 - sy) < step_rows ? (y1 - sy) : step_rows;
#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
        uint8_t *p = s_buf;
#else
        uint16_t *p = (uint16_t *)s_buf;
#endif
        for (int r = 0; r < rows; r++) {
            const int font_row = len ? (sy + r - y) / scale : LCD_TFT_FONT_H;
            for (int sx = x0; sx < x1; sx++) {
                bool is_fg = false;
                if (font_row >= 0 && font_row < LCD_TFT_FONT_H) {
                    const int tx = sx - x - text_x;
                    if (tx >= 0 && tx < (int)len * cell_w) {
                        const int col = (tx % cell_w) / scale;
                        if (col < 5 && ((glyph_of(text[tx / cell_w])[col] >> font_row) & 0x01)) {
                            is_fg = true;
                        }
                    }
                }
#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
                if (is_fg) {
                    *p++ = fg_r;
                    *p++ = fg_g;
                    *p++ = fg_b;
                } else {
                    *p++ = bg_r;
                    *p++ = bg_g;
                    *p++ = bg_b;
                }
#else
                *p++ = is_fg ? fg_s : bg_s;
#endif
            }
        }
        xSemaphoreTake(s_trans_done, 0); // drop any stale notification
        ESP_RETURN_ON_ERROR(esp_lcd_panel_draw_bitmap(s_panel, x0, sy, x0 + cw, sy + rows, s_buf),
                            TAG, "draw bitmap failed");
        // Wait until DMA is done with s_buf before reusing it
        ESP_RETURN_ON_FALSE(xSemaphoreTake(s_trans_done, LCD_TFT_TRANS_TIMEOUT) == pdTRUE, ESP_ERR_TIMEOUT,
                            TAG, "color transfer timeout");
    }
    return ESP_OK;
}

esp_err_t lcd_tft_fill_rect(int x, int y, int w, int h, uint16_t color)
{
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t ret = render_box(x, y, w, h, 0, NULL, 1, color, color);
    xSemaphoreGive(s_lock);
    return ret;
}

esp_err_t lcd_tft_fill_screen(uint16_t color)
{
    return lcd_tft_fill_rect(0, 0, LCD_TFT_H_RES, LCD_TFT_V_RES, color);
}

esp_err_t lcd_tft_draw_string(int x, int y, const char *text, uint8_t scale, uint16_t fg, uint16_t bg)
{
    ESP_RETURN_ON_FALSE(text && scale, ESP_ERR_INVALID_ARG, TAG, "invalid argument");
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_INVALID_STATE, TAG, "not initialized");
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t ret = render_box(x, y, lcd_tft_text_width(text, scale), LCD_TFT_FONT_H * scale, 0, text, scale, fg, bg);
    xSemaphoreGive(s_lock);
    return ret;
}

esp_err_t lcd_tft_draw_text_line(int y, const char *text, uint8_t scale, uint16_t fg, uint16_t bg,
                                 lcd_tft_align_t align)
{
    ESP_RETURN_ON_FALSE(text && scale, ESP_ERR_INVALID_ARG, TAG, "invalid argument");
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_INVALID_STATE, TAG, "not initialized");

    // Trailing 1px column of the last glyph is blank, ignore it when aligning
    const int tw = lcd_tft_text_width(text, scale) - scale;
    int text_x = 0;
    switch (align) {
    case LCD_TFT_ALIGN_CENTER:
        text_x = (LCD_TFT_H_RES - tw) / 2;
        break;
    case LCD_TFT_ALIGN_RIGHT:
        text_x = LCD_TFT_H_RES - tw;
        break;
    default:
        break;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t ret = render_box(0, y, LCD_TFT_H_RES, LCD_TFT_FONT_H * scale, text_x, text, scale, fg, bg);
    xSemaphoreGive(s_lock);
    return ret;
}

esp_err_t lcd_tft_draw_bitmap_1bit(int x, int y, int w, int h, const uint8_t *bitmap,
                                   uint16_t fg, uint16_t bg)
{
    ESP_RETURN_ON_FALSE(bitmap && w > 0 && h > 0, ESP_ERR_INVALID_ARG, TAG, "invalid bitmap arg");
    ESP_RETURN_ON_FALSE(s_lock && s_panel && s_buf, ESP_ERR_INVALID_STATE, TAG, "not initialized");

    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > LCD_TFT_H_RES ? LCD_TFT_H_RES : (x + w);
    int y1 = (y + h) > LCD_TFT_V_RES ? LCD_TFT_V_RES : (y + h);
    if (x0 >= x1 || y0 >= y1) {
        return ESP_OK;
    }

    const int row_bytes = (w + 7) / 8;
    const int cw = x1 - x0;
    const int max_rows = (LCD_TFT_H_RES * LCD_TFT_BUF_LINES) / cw;
    const int step_rows = max_rows > 0 ? max_rows : 1;

#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
    const uint8_t fg_r = (uint8_t)((fg >> 8) & 0xF8);
    const uint8_t fg_g = (uint8_t)((fg >> 3) & 0xFC);
    const uint8_t fg_b = (uint8_t)((fg << 3) & 0xF8);
    const uint8_t bg_r = (uint8_t)((bg >> 8) & 0xF8);
    const uint8_t bg_g = (uint8_t)((bg >> 3) & 0xFC);
    const uint8_t bg_b = (uint8_t)((bg << 3) & 0xF8);
#else
    const uint16_t fg_s = (uint16_t)((fg >> 8) | (fg << 8));
    const uint16_t bg_s = (uint16_t)((bg >> 8) | (bg << 8));
#endif

    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t ret = ESP_OK;

    for (int sy = y0; sy < y1; sy += step_rows) {
        const int rows = (y1 - sy) < step_rows ? (y1 - sy) : step_rows;
#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
        uint8_t *p = s_buf;
#else
        uint16_t *p = (uint16_t *)s_buf;
#endif
        for (int r = 0; r < rows; r++) {
            const uint8_t *src_row = bitmap + (sy + r - y) * row_bytes;
            for (int sx = x0; sx < x1; sx++) {
                const int bx = sx - x;
                const bool is_fg = (src_row[bx >> 3] & (0x80u >> (bx & 7))) != 0;
#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
                if (is_fg) {
                    *p++ = fg_r;
                    *p++ = fg_g;
                    *p++ = fg_b;
                } else {
                    *p++ = bg_r;
                    *p++ = bg_g;
                    *p++ = bg_b;
                }
#else
                *p++ = is_fg ? fg_s : bg_s;
#endif
            }
        }
        xSemaphoreTake(s_trans_done, 0);
        ret = esp_lcd_panel_draw_bitmap(s_panel, x0, sy, x0 + cw, sy + rows, s_buf);
        if (ret != ESP_OK) {
            break;
        }
        if (xSemaphoreTake(s_trans_done, LCD_TFT_TRANS_TIMEOUT) != pdTRUE) {
            ret = ESP_ERR_TIMEOUT;
            break;
        }
    }

    xSemaphoreGive(s_lock);
    return ret;
}

esp_err_t lcd_tft_draw_rgb565_rect(int x, int y, int w, int h, const uint16_t *pixels)
{
    ESP_RETURN_ON_FALSE(pixels && w > 0 && h > 0, ESP_ERR_INVALID_ARG, TAG, "invalid rgb565 arg");
    ESP_RETURN_ON_FALSE(s_lock && s_panel && s_buf, ESP_ERR_INVALID_STATE, TAG, "not initialized");

    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > LCD_TFT_H_RES ? LCD_TFT_H_RES : (x + w);
    int y1 = (y + h) > LCD_TFT_V_RES ? LCD_TFT_V_RES : (y + h);
    if (x0 >= x1 || y0 >= y1) {
        return ESP_OK;
    }

    const int cw = x1 - x0;
    const int max_rows = (LCD_TFT_H_RES * LCD_TFT_BUF_LINES) / cw;
    const int step_rows = max_rows > 0 ? max_rows : 1;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t ret = ESP_OK;

    for (int sy = y0; sy < y1; sy += step_rows) {
        const int rows = (y1 - sy) < step_rows ? (y1 - sy) : step_rows;
#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
        uint8_t *p = s_buf;
#else
        uint16_t *p = (uint16_t *)s_buf;
#endif
        for (int r = 0; r < rows; r++) {
            const uint16_t *src = pixels + (sy + r - y) * w + (x0 - x);
            for (int c = 0; c < cw; c++) {
                uint16_t px = src[c];
#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
                *p++ = (uint8_t)((px >> 8) & 0xF8);
                *p++ = (uint8_t)((px >> 3) & 0xFC);
                *p++ = (uint8_t)((px << 3) & 0xF8);
#else
                *p++ = (uint16_t)((px >> 8) | (px << 8));
#endif
            }
        }
        xSemaphoreTake(s_trans_done, 0);
        ret = esp_lcd_panel_draw_bitmap(s_panel, x0, sy, x0 + cw, sy + rows, s_buf);
        if (ret != ESP_OK) {
            break;
        }
        if (xSemaphoreTake(s_trans_done, LCD_TFT_TRANS_TIMEOUT) != pdTRUE) {
            ret = ESP_ERR_TIMEOUT;
            break;
        }
    }

    xSemaphoreGive(s_lock);
    return ret;
}

esp_err_t lcd_tft_touch_init(void)
{
#if CONFIG_LCD_TFT_TOUCH_ENABLED
    ESP_RETURN_ON_FALSE(s_panel != NULL, ESP_ERR_INVALID_STATE, TAG, "call lcd_tft_init() first");
    if (s_tp != NULL) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initialize XPT2046 touch (CS=%d, IRQ=%d)",
             CONFIG_LCD_TFT_TOUCH_PIN_CS, CONFIG_LCD_TFT_TOUCH_PIN_IRQ);

#if CONFIG_LCD_TFT_TOUCH_SEPARATE_SPI
    spi_bus_config_t tp_buscfg = {
        .sclk_io_num = CONFIG_LCD_TFT_TOUCH_PIN_CLK,
        .mosi_io_num = CONFIG_LCD_TFT_TOUCH_PIN_MOSI,
        .miso_io_num = CONFIG_LCD_TFT_TOUCH_PIN_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 64,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_TFT_TOUCH_HOST, &tp_buscfg, SPI_DMA_CH_AUTO),
                        TAG, "touch spi bus init failed");
    const spi_host_device_t tp_host = LCD_TFT_TOUCH_HOST;
#else
    const spi_host_device_t tp_host = LCD_TFT_HOST;
#endif

    esp_lcd_panel_io_spi_config_t tp_io_config = ESP_LCD_TOUCH_IO_SPI_XPT2046_CONFIG(CONFIG_LCD_TFT_TOUCH_PIN_CS);
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)tp_host, &tp_io_config, &s_tp_io),
                        TAG, "touch panel io failed");

#if CONFIG_LCD_TFT_TOUCH_SWAP_XY
    const uint8_t t_swap_xy = 1;
#else
    const uint8_t t_swap_xy = 0;
#endif
#if CONFIG_LCD_TFT_TOUCH_MIRROR_X
    const uint8_t t_mirror_x = 1;
#else
    const uint8_t t_mirror_x = 0;
#endif
#if CONFIG_LCD_TFT_TOUCH_MIRROR_Y
    const uint8_t t_mirror_y = 1;
#else
    const uint8_t t_mirror_y = 0;
#endif

    esp_lcd_touch_config_t tp_cfg = {
        .x_max = LCD_TFT_H_RES,
        .y_max = LCD_TFT_V_RES,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = CONFIG_LCD_TFT_TOUCH_PIN_IRQ,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = t_swap_xy,
            .mirror_x = t_mirror_x,
            .mirror_y = t_mirror_y,
        },
    };
    ESP_RETURN_ON_ERROR(esp_lcd_touch_new_spi_xpt2046(s_tp_io, &tp_cfg, &s_tp), TAG, "new xpt2046 failed");
    ESP_LOGI(TAG, "XPT2046 touch ready");
#endif
    return ESP_OK;
}

bool lcd_tft_touch_read(uint16_t *x, uint16_t *y)
{
#if CONFIG_LCD_TFT_TOUCH_ENABLED
    if (!s_tp || !s_lock) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = esp_lcd_touch_read_data(s_tp);
    uint16_t tx[1] = {0}, ty[1] = {0};
    uint8_t cnt = 0;
    bool pressed = (err == ESP_OK) && esp_lcd_touch_get_coordinates(s_tp, tx, ty, NULL, &cnt, 1);
    xSemaphoreGive(s_lock);

    if (pressed && cnt > 0) {
        ESP_LOGI(TAG, "Touch: x=%u y=%u", tx[0], ty[0]);
        if (x) *x = tx[0];
        if (y) *y = ty[0];
        return true;
    }

#if CONFIG_LCD_TFT_TOUCH_PIN_IRQ >= 0
    // Fallback: T_IRQ is active LOW when the resistive screen is pressed
    if (gpio_get_level(CONFIG_LCD_TFT_TOUCH_PIN_IRQ) == 0) {
        ESP_LOGI(TAG, "Touch detected via T_IRQ (GPIO %d)", CONFIG_LCD_TFT_TOUCH_PIN_IRQ);
        return true;
    }
#endif
#else
    (void)x;
    (void)y;
#endif
    return false;
}
