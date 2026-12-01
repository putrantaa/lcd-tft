/*
 * Premium dark-mode Clock & Weather UI built with esp_lvgl_port (LVGL 9).
 */
#pragma once

#include <stdbool.h>
#include <time.h>
#include "esp_err.h"
#include "weather_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Initialize the LVGL port task once at startup. */
esp_err_t ui_weather_init(void);

/** @brief Attach LVGL display and render Page 1 (Clock & Weather). */
esp_err_t ui_weather_enter(const struct tm *t, bool ntp_synced, const weather_data_t *w);

/** @brief Detach LVGL display and restore lcd_tft's direct SPI callback (for Page 2 / Page 3). */
void ui_weather_exit(void);

/** @brief Update clock, date, and NTP status pill on Page 1. */
void ui_weather_update_time(const struct tm *t, bool ntp_synced);

/** @brief Update Today's Weather card and 7-Day Forecast card on Page 1. */
void ui_weather_update_weather(const weather_data_t *w);

/** @brief Render Page 2 (World Map) using the same LVGL dark theme & Montserrat fonts. */
esp_err_t ui_map_enter(const struct tm *t, const weather_data_t *w);

/** @brief Update live clock pill on Page 2. */
void ui_map_update_time(const struct tm *t);

/** @brief Update weather summary pill on Page 2. */
void ui_map_update_weather(const weather_data_t *w);

#ifdef __cplusplus
}
#endif
