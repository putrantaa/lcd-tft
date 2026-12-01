/*
 * Digital clock + today's weather + 7-day forecast on an SPI TFT LCD (480x320).
 *
 * A FreeRTOS task drives the LCD (components/lcd_tft) and a background task
 * (components/weather_service) fetches live weather from Open-Meteo over HTTPS.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <math.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_err.h"
#include "driver/gpio.h"
#include "lcd_tft.h"
#include "weather_service.h"
#include "world_map.h"
#include "flappy_bird.h"
#include "ui_weather.h"
#if CONFIG_CLOCK_USE_SNTP || CONFIG_WEATHER_ENABLED
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#endif
#if CONFIG_CLOCK_USE_SNTP
#include "esp_netif_sntp.h"
#endif

static const char *TAG = "clock";

#define WIFI_CONNECTED_BIT BIT0

static volatile bool s_time_synced = false;
#if CONFIG_CLOCK_USE_SNTP || CONFIG_WEATHER_ENABLED
static EventGroupHandle_t s_wifi_ev;
#endif

/* ------------------------------------------------------------------------- */
/* Time & Wi-Fi                                                              */
/* ------------------------------------------------------------------------- */

/* Set the system clock from the compile time (__DATE__ / __TIME__, local time) */
static void clock_set_from_build_time(void)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char mon[4] = {0};
    struct tm tm = {0};

    sscanf(__DATE__, "%3s %d %d", mon, &tm.tm_mday, &tm.tm_year);
    sscanf(__TIME__, "%d:%d:%d", &tm.tm_hour, &tm.tm_min, &tm.tm_sec);
    const char *p = strstr(months, mon);
    tm.tm_mon = p ? (int)(p - months) / 3 : 0;
    tm.tm_year -= 1900;
    tm.tm_isdst = -1;

    struct timeval tv = { .tv_sec = mktime(&tm), .tv_usec = 0 };
    settimeofday(&tv, NULL);
    ESP_LOGI(TAG, "Clock set from build time: %s %s", __DATE__, __TIME__);
}

#if CONFIG_CLOCK_USE_SNTP || CONFIG_WEATHER_ENABLED
static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_wifi_ev, WIFI_CONNECTED_BIT);
        ESP_LOGW(TAG, "Wi-Fi disconnected, retrying...");
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_wifi_ev, WIFI_CONNECTED_BIT);
    }
}

#if CONFIG_CLOCK_USE_SNTP
static void sntp_sync_cb(struct timeval *tv)
{
    (void)tv;
    s_time_synced = true;
    ESP_LOGI(TAG, "Time synchronized via SNTP");
}
#endif

static void network_init_task(void *arg)
{
    (void)arg;
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL));

    if (strlen(CONFIG_CLOCK_WIFI_SSID) == 0) {
        ESP_LOGW(TAG, "Wi-Fi SSID is empty; set CONFIG_CLOCK_WIFI_SSID in menuconfig");
        vTaskDelete(NULL);
        return;
    }

    wifi_config_t wifi_config = {0};
    strlcpy((char *)wifi_config.sta.ssid, CONFIG_CLOCK_WIFI_SSID, sizeof(wifi_config.sta.ssid));
    strlcpy((char *)wifi_config.sta.password, CONFIG_CLOCK_WIFI_PASSWORD, sizeof(wifi_config.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "Connecting to Wi-Fi SSID \"%s\"", CONFIG_CLOCK_WIFI_SSID);

#if CONFIG_CLOCK_USE_SNTP
    esp_sntp_config_t sntp_config = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_CLOCK_SNTP_SERVER);
    sntp_config.sync_cb = sntp_sync_cb;
    ESP_ERROR_CHECK(esp_netif_sntp_init(&sntp_config));
#endif

    vTaskDelete(NULL);
}
#endif // CONFIG_CLOCK_USE_SNTP || CONFIG_WEATHER_ENABLED

/* ------------------------------------------------------------------------- */
/* LCD UI helpers (for Page 2 World Map)                                     */
/* ------------------------------------------------------------------------- */

/* Clear a horizontal box and draw centered text inside it */
static void draw_centered_box(int bx, int by, int bw, const char *text, uint8_t scale, uint16_t fg, uint16_t bg)
{
    const int bh = LCD_TFT_FONT_H * scale;
    const int tw = lcd_tft_text_width(text, scale) - scale;
    int tx = bx + (bw - tw) / 2;
    if (tx < bx) {
        tx = bx;
    }
    lcd_tft_fill_rect(bx, by, bw, bh, bg);
    lcd_tft_draw_string(tx, by, text, scale, fg, bg);
}

/* ------------------------------------------------------------------------- */
/* Page 2: World Map                                                         */
/* ------------------------------------------------------------------------- */

typedef enum {
    PAGE_CLOCK = 0,
    PAGE_MAP = 1,
    PAGE_GAME = 2,
} ui_page_t;

static void draw_map_page(const weather_data_t *w, uint16_t bg)
{
    const int sw = lcd_tft_width();
    const int sh = lcd_tft_height();
    const bool portrait = sh > sw;

#if CONFIG_WEATHER_ENABLED
    const float lat = strtof(CONFIG_WEATHER_LATITUDE, NULL);
    const float lon = strtof(CONFIG_WEATHER_LONGITUDE, NULL);
    const char *loc_name = CONFIG_WEATHER_LOCATION_NAME;
#else
    const float lat = -7.76607f;
    const float lon = 110.33558f;
    const char *loc_name = "Yogyakarta";
#endif

    lcd_tft_fill_screen(bg);

    // Header
    draw_centered_box(0, 10, sw, "DEVICE LOCATION", 2, LCD_TFT_COLOR_CYAN, bg);
    lcd_tft_fill_rect(12, 34, sw - 24, 2, LCD_TFT_COLOR_GRAY);

    // World Map (300 x 150) centered horizontally
    const int map_x = (sw - WORLD_MAP_WIDTH) / 2;
    const int map_y = portrait ? 72 : 44;
    world_map_draw(map_x, map_y, lat, lon);

    char buf[48];
    if (portrait) {
        draw_centered_box(0, 240, sw, loc_name, 3, LCD_TFT_COLOR_CYAN, bg);

        snprintf(buf, sizeof(buf), "Lat: %.4f", lat);
        draw_centered_box(0, 280, sw, buf, 2, LCD_TFT_COLOR_WHITE, bg);

        snprintf(buf, sizeof(buf), "Lon: %.4f", lon);
        draw_centered_box(0, 306, sw, buf, 2, LCD_TFT_COLOR_WHITE, bg);

        if (w && w->valid) {
            snprintf(buf, sizeof(buf), "%.1f C | %s",
                     w->current.temperature_c, weather_code_to_str(w->current.wmo_code));
            draw_centered_box(0, 348, sw, buf, 2, LCD_TFT_COLOR_ORANGE, bg);
        }

        lcd_tft_fill_rect(12, 434, sw - 24, 2, LCD_TFT_COLOR_GRAY);
        draw_centered_box(0, 448, sw, "< Press Btn: Game >", 2, LCD_TFT_COLOR_GRAY, bg);
    } else {
        snprintf(buf, sizeof(buf), "%s (%.4f, %.4f)", loc_name, lat, lon);
        draw_centered_box(0, 206, sw, buf, 2, LCD_TFT_COLOR_WHITE, bg);

        if (w && w->valid) {
            snprintf(buf, sizeof(buf), "%.1f C | %s | Hum %d%%",
                     w->current.temperature_c, weather_code_to_str(w->current.wmo_code),
                     w->current.humidity_pct);
            draw_centered_box(0, 234, sw, buf, 2, LCD_TFT_COLOR_ORANGE, bg);
        }

        draw_centered_box(0, 292, sw, "< Press Btn: Game >", 2, LCD_TFT_COLOR_GRAY, bg);
    }
}

static void page_button_init(void)
{
#if CONFIG_CLOCK_BTN_PAGE_GPIO >= 0
    gpio_config_t btn_cfg = {
        .pin_bit_mask = 1ULL << CONFIG_CLOCK_BTN_PAGE_GPIO,
        .mode = GPIO_MODE_INPUT,
#if CONFIG_CLOCK_BTN_ACTIVE_LOW
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
#else
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
#endif
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn_cfg));
    ESP_LOGI(TAG, "Page switch button initialized on GPIO %d", CONFIG_CLOCK_BTN_PAGE_GPIO);
#endif
#if CONFIG_CLOCK_BTN_ACTION_GPIO >= 0
    gpio_config_t act_cfg = {
        .pin_bit_mask = 1ULL << CONFIG_CLOCK_BTN_ACTION_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&act_cfg));
    ESP_LOGI(TAG, "Game action button initialized on GPIO %d", CONFIG_CLOCK_BTN_ACTION_GPIO);
#endif
}

static bool page_button_is_pressed(void)
{
#if CONFIG_CLOCK_BTN_PAGE_GPIO >= 0
    int level = gpio_get_level(CONFIG_CLOCK_BTN_PAGE_GPIO);
#if CONFIG_CLOCK_BTN_ACTIVE_LOW
    return level == 0;
#else
    return level != 0;
#endif
#else
    return false;
#endif
}

static bool action_button_is_pressed(void)
{
#if CONFIG_CLOCK_BTN_ACTION_GPIO >= 0
    return gpio_get_level(CONFIG_CLOCK_BTN_ACTION_GPIO) == 0;
#else
    return false;
#endif
}

/* ------------------------------------------------------------------------- */
/* LCD FreeRTOS task                                                         */
/* ------------------------------------------------------------------------- */

static void lcd_tft_task(void *arg)
{
    (void)arg;
    const uint16_t bg = LCD_TFT_COLOR_BLACK;

    esp_err_t err = lcd_tft_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LCD init failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    if (lcd_tft_touch_init() != ESP_OK) {
        ESP_LOGW(TAG, "Touch init failed; continuing without touch");
    }
    page_button_init();
    ESP_ERROR_CHECK(ui_weather_init());

    const bool portrait = lcd_tft_height() > lcd_tft_width();

    ui_page_t page = PAGE_CLOCK;
    weather_data_t weather = {0};

    time_t init_now = time(NULL);
    struct tm init_tm;
    localtime_r(&init_now, &init_tm);
    ESP_ERROR_CHECK(ui_weather_enter(&init_tm, s_time_synced, NULL));

    int last_sec = -1;
    uint32_t last_weather_gen = 0;
    bool was_btn = false;
    bool was_act = false;
    bool long_press_handled = false;
    TickType_t btn_down_tick = 0;
    TickType_t last_switch_tick = 0;
    TickType_t game_last_wake = 0;
    char buf[48];

    while (1) {
        TickType_t now_tick = xTaskGetTickCount();
        bool btn = page_button_is_pressed() || lcd_tft_touch_read(NULL, NULL);
        bool act = action_button_is_pressed();
        bool btn_edge = btn && !was_btn;
        bool act_edge = act && !was_act;
        (void)act_edge;

        if (btn_edge) {
            btn_down_tick = now_tick;
            long_press_handled = false;
        }

        bool switch_page = false;
        bool game_flap = false;

        if (page == PAGE_GAME) {
#if CONFIG_CLOCK_BTN_ACTION_GPIO >= 0
            // 2-button mode: Page button switches page, Action button flaps
            if (btn_edge && (now_tick - last_switch_tick) > pdMS_TO_TICKS(300)) {
                switch_page = true;
            }
            game_flap = act_edge;
#else
            // 1-button mode: short press = Flap, hold >= 700 ms = exit to Page 1
            if (btn_edge) {
                game_flap = true;
            }
            if (btn && !long_press_handled && (now_tick - btn_down_tick) >= pdMS_TO_TICKS(700)) {
                long_press_handled = true;
                switch_page = true;
            }
#endif
        } else {
            if (btn_edge && (now_tick - last_switch_tick) > pdMS_TO_TICKS(300)) {
                switch_page = true;
            }
        }

        was_btn = btn;
        was_act = act;

        if (switch_page) {
            last_switch_tick = now_tick;
            ui_page_t prev_page = page;
            page = (ui_page_t)((page + 1) % 3);
            ESP_LOGI(TAG, "Switched to page %d", (int)page + 1);

            if (prev_page == PAGE_CLOCK) {
                ui_weather_exit();
            }

            if (page == PAGE_CLOCK) {
                time_t now_s = time(NULL);
                struct tm t_s;
                localtime_r(&now_s, &t_s);
                ui_weather_enter(&t_s, s_time_synced, weather.valid ? &weather : NULL);
                last_sec = t_s.tm_sec;
            } else if (page == PAGE_MAP) {
                draw_map_page(weather.valid ? &weather : NULL, bg);
                last_sec = -1;
            } else {
                flappy_bird_enter();
                game_last_wake = xTaskGetTickCount();
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        if (page == PAGE_GAME) {
            flappy_bird_update(game_flap);
            vTaskDelayUntil(&game_last_wake, pdMS_TO_TICKS(28));
            continue;
        }

        time_t now = time(NULL);
        struct tm t;
        localtime_r(&now, &t);

        if (t.tm_sec != last_sec) {
            last_sec = t.tm_sec;

            if (page == PAGE_CLOCK) {
                ui_weather_update_time(&t, s_time_synced);
            } else {
                // Live clock on Map page
                snprintf(buf, sizeof(buf), "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
                draw_centered_box(0, portrait ? 44 : 264, lcd_tft_width(), buf, 2, LCD_TFT_COLOR_YELLOW, bg);
            }
        }

        // Redraw weather panels only when new data arrives
        if (weather_service_get_data(&weather) && weather.generation != last_weather_gen) {
            last_weather_gen = weather.generation;
            if (page == PAGE_CLOCK) {
                ui_weather_update_weather(&weather);
            } else {
                draw_map_page(&weather, bg);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void app_main(void)
{
    setenv("TZ", CONFIG_CLOCK_TIMEZONE, 1);
    tzset();
    clock_set_from_build_time();

    xTaskCreate(lcd_tft_task, "lcd_tft", CONFIG_CLOCK_LCD_TASK_STACK_SIZE, NULL,
                CONFIG_CLOCK_LCD_TASK_PRIORITY, NULL);

#if CONFIG_CLOCK_USE_SNTP || CONFIG_WEATHER_ENABLED
    s_wifi_ev = xEventGroupCreate();
    xTaskCreate(network_init_task, "net_init", 4096, NULL, 4, NULL);
#endif

#if CONFIG_WEATHER_ENABLED
    ESP_ERROR_CHECK(weather_service_start(s_wifi_ev, WIFI_CONNECTED_BIT));
#endif
}
