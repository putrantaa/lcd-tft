/*
 * Open-Meteo weather service (current weather + 7-day forecast).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WEATHER_FORECAST_DAYS 7

typedef struct {
    float temperature_c;
    int humidity_pct;
    float wind_kmh;
    int wmo_code;
} weather_current_t;

typedef struct {
    char day_name[4];     // "Mon", "Tue", ...
    float temp_max_c;
    float temp_min_c;
    int precip_prob_pct;
    int wmo_code;
} weather_day_t;

typedef struct {
    bool valid;
    uint32_t generation;  // increments on every successful fetch
    weather_current_t current;
    weather_day_t days[WEATHER_FORECAST_DAYS];
    int day_count;
} weather_data_t;

/**
 * @brief Start the background FreeRTOS task that fetches weather data.
 *
 * @param wifi_event_group Event group signaled when Wi-Fi obtains an IP.
 * @param connected_bit    Bit in @p wifi_event_group indicating IP connectivity.
 */
esp_err_t weather_service_start(EventGroupHandle_t wifi_event_group, EventBits_t connected_bit);

/**
 * @brief Copy the latest cached weather data in a thread-safe manner.
 *
 * @return true if @p out contains valid weather data, false if not yet fetched.
 */
bool weather_service_get_data(weather_data_t *out);

/** @brief Human-readable condition string for a WMO weather code (e.g. "Partly Cloudy"). */
const char *weather_code_to_str(int wmo_code);

/** @brief 3-4 char short condition tag for compact forecast columns (e.g. "CLR", "RAIN"). */
const char *weather_code_to_short(int wmo_code);

#ifdef __cplusplus
}
#endif
