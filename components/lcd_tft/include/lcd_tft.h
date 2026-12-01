/*
 * Simple SPI TFT LCD driver (ILI9488 / ILI9341 / ST7789) built on top of ESP-IDF esp_lcd.
 *
 * Provides panel initialization from Kconfig (menuconfig -> "LCD TFT Configuration")
 * and a tiny text renderer using an embedded 5x7 bitmap font that can be scaled.
 * All drawing functions are thread-safe.
 */
#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "esp_lcd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Convert 8-bit R, G, B to RGB565 */
#define LCD_TFT_RGB565(r, g, b) \
    ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | (((b) & 0xF8) >> 3)))

#define LCD_TFT_COLOR_BLACK   LCD_TFT_RGB565(0, 0, 0)
#define LCD_TFT_COLOR_WHITE   LCD_TFT_RGB565(255, 255, 255)
#define LCD_TFT_COLOR_RED     LCD_TFT_RGB565(255, 0, 0)
#define LCD_TFT_COLOR_GREEN   LCD_TFT_RGB565(0, 255, 0)
#define LCD_TFT_COLOR_BLUE    LCD_TFT_RGB565(0, 0, 255)
#define LCD_TFT_COLOR_YELLOW  LCD_TFT_RGB565(255, 255, 0)
#define LCD_TFT_COLOR_CYAN    LCD_TFT_RGB565(0, 255, 255)
#define LCD_TFT_COLOR_ORANGE  LCD_TFT_RGB565(255, 165, 0)
#define LCD_TFT_COLOR_GRAY    LCD_TFT_RGB565(128, 128, 128)
#define LCD_TFT_COLOR_NAVY    LCD_TFT_RGB565(0, 0, 64)

/** Font cell size in pixels at scale 1 (5x7 glyph + 1 px spacing, 8 rows incl. descender) */
#define LCD_TFT_FONT_W 6
#define LCD_TFT_FONT_H 8

/** Horizontal alignment for lcd_tft_draw_text_line() */
typedef enum {
    LCD_TFT_ALIGN_LEFT = 0,
    LCD_TFT_ALIGN_CENTER,
    LCD_TFT_ALIGN_RIGHT,
} lcd_tft_align_t;

/**
 * @brief Initialize SPI bus, LCD panel and backlight using Kconfig settings.
 *
 * @return ESP_OK on success, otherwise an error code from esp_lcd / SPI driver.
 */
esp_err_t lcd_tft_init(void);

/** @brief Display width in pixels (CONFIG_LCD_TFT_H_RES) */
int lcd_tft_width(void);

/** @brief Display height in pixels (CONFIG_LCD_TFT_V_RES) */
int lcd_tft_height(void);

/** @brief Get the underlying esp_lcd panel handle (NULL before init) */
esp_lcd_panel_handle_t lcd_tft_get_panel(void);

/** @brief Get the underlying esp_lcd panel IO handle (NULL before init) */
esp_lcd_panel_io_handle_t lcd_tft_get_io(void);

/** @brief Re-register lcd_tft's internal color_trans_done callback (e.g. after LVGL detaches) */
esp_err_t lcd_tft_restore_io_cb(void);

/**
 * @brief Fill a rectangle with a solid color. The rectangle is clipped to the screen.
 */
esp_err_t lcd_tft_fill_rect(int x, int y, int w, int h, uint16_t color);

/** @brief Fill the whole screen with a solid color */
esp_err_t lcd_tft_fill_screen(uint16_t color);

/**
 * @brief Width in pixels of a string rendered at the given scale.
 */
int lcd_tft_text_width(const char *text, uint8_t scale);

/**
 * @brief Draw a string with its top-left corner at (x, y).
 *
 * Only the text bounding box is painted (glyph pixels with @p fg, rest with @p bg).
 */
esp_err_t lcd_tft_draw_string(int x, int y, const char *text, uint8_t scale, uint16_t fg, uint16_t bg);

/**
 * @brief Draw a full-width text line (band) starting at row @p y.
 *
 * The whole band (screen width x LCD_TFT_FONT_H*scale) is repainted with @p bg,
 * so previous, longer text is cleared automatically. Ideal for values that change.
 */
esp_err_t lcd_tft_draw_text_line(int y, const char *text, uint8_t scale, uint16_t fg, uint16_t bg,
                                 lcd_tft_align_t align);

/**
 * @brief Draw a 1-bit packed monochrome bitmap (MSB first, row-major, ceil(w/8) bytes per row).
 *
 * Set bits are drawn with @p fg, cleared bits with @p bg. Clipped to the screen.
 */
esp_err_t lcd_tft_draw_bitmap_1bit(int x, int y, int w, int h, const uint8_t *bitmap,
                                   uint16_t fg, uint16_t bg);

/**
 * @brief Draw an RGB565 pixel buffer (row-major, w * h pixels) at (x, y).
 *
 * Automatically converts to 18-bit RGB666 on ILI9488. Clipped to the screen.
 */
esp_err_t lcd_tft_draw_rgb565_rect(int x, int y, int w, int h, const uint16_t *pixels);

/**
 * @brief Initialize the XPT2046 touch controller on the shared LCD SPI bus.
 *
 * Must be called after lcd_tft_init(). Returns ESP_OK if touch is disabled in Kconfig.
 */
esp_err_t lcd_tft_touch_init(void);

/**
 * @brief Read current touch state and coordinates.
 *
 * @param[out] x Optional pointer to receive X coordinate (may be NULL).
 * @param[out] y Optional pointer to receive Y coordinate (may be NULL).
 * @return true if the screen is currently touched, false otherwise.
 */
bool lcd_tft_touch_read(uint16_t *x, uint16_t *y);

#ifdef __cplusplus
}
#endif
