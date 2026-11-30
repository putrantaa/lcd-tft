/*
 * Open-Meteo weather service (current weather + 7-day forecast).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "cJSON.h"
#include "weather_service.h"

static const char *TAG = "weather";

#define WEATHER_HTTP_BUF_SIZE 4096
#define WEATHER_RETRY_DELAY_S 30

typedef struct {
    EventGroupHandle_t wifi_ev;
    EventBits_t connected_bit;
} weather_ctx_t;

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} http_resp_t;

static SemaphoreHandle_t s_lock;
static weather_data_t s_data;
static weather_ctx_t s_ctx;

/* Sakamoto's algorithm: 0=Sun .. 6=Sat */
static int day_of_week(int y, int m, int d)
{
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) {
        y -= 1;
    }
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static void date_to_short_day(const char *iso_date, char out[4])
{
    static const char *const days[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    int y = 0, m = 0, d = 0;
    if (iso_date && sscanf(iso_date, "%d-%d-%d", &y, &m, &d) == 3 && m >= 1 && m <= 12 && d >= 1 && d <= 31) {
        int dow = day_of_week(y, m, d);
        memcpy(out, days[dow], 4);
    } else {
        memcpy(out, "---", 4);
    }
}

const char *weather_code_to_str(int code)
{
    if (code == 0) return "Clear Sky";
    if (code == 1) return "Mainly Clear";
    if (code == 2) return "Partly Cloudy";
    if (code == 3) return "Overcast";
    if (code == 45 || code == 48) return "Foggy";
    if (code >= 51 && code <= 57) return "Drizzle";
    if (code >= 61 && code <= 65) return "Rain";
    if (code == 66 || code == 67) return "Freezing Rain";
    if (code >= 71 && code <= 77) return "Snow";
    if (code >= 80 && code <= 82) return "Rain Showers";
    if (code == 85 || code == 86) return "Snow Showers";
    if (code >= 95 && code <= 99) return "Thunderstorm";
    return "Unknown";
}

const char *weather_code_to_short(int code)
{
    if (code == 0 || code == 1) return "CLR";
    if (code == 2 || code == 3) return "CLD";
    if (code == 45 || code == 48) return "FOG";
    if (code >= 51 && code <= 57) return "DRZ";
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "RAIN";
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "SNOW";
    if (code >= 95 && code <= 99) return "STRM";
    return "---";
}

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    http_resp_t *resp = (http_resp_t *)evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_DATA && resp && evt->data_len > 0) {
        size_t avail = resp->cap - 1 - resp->len;
        size_t to_copy = (size_t)evt->data_len < avail ? (size_t)evt->data_len : avail;
        if (to_copy > 0) {
            memcpy(resp->buf + resp->len, evt->data, to_copy);
            resp->len += to_copy;
            resp->buf[resp->len] = '\0';
        }
    }
    return ESP_OK;
}

static bool parse_open_meteo_json(const char *json_str, weather_data_t *out)
{
    cJSON *root = cJSON_Parse(json_str);
    if (!root) {
        ESP_LOGE(TAG, "JSON parse failed");
        return false;
    }

    cJSON *cur = cJSON_GetObjectItemCaseSensitive(root, "current");
    cJSON *daily = cJSON_GetObjectItemCaseSensitive(root, "daily");
    if (!cJSON_IsObject(cur) || !cJSON_IsObject(daily)) {
        ESP_LOGE(TAG, "Missing current/daily objects in JSON");
        cJSON_Delete(root);
        return false;
    }

    cJSON *temp = cJSON_GetObjectItemCaseSensitive(cur, "temperature_2m");
    cJSON *hum = cJSON_GetObjectItemCaseSensitive(cur, "relative_humidity_2m");
    cJSON *wcode = cJSON_GetObjectItemCaseSensitive(cur, "weather_code");
    cJSON *wind = cJSON_GetObjectItemCaseSensitive(cur, "wind_speed_10m");

    out->current.temperature_c = cJSON_IsNumber(temp) ? (float)temp->valuedouble : 0.0f;
    out->current.humidity_pct = cJSON_IsNumber(hum) ? hum->valueint : 0;
    out->current.wmo_code = cJSON_IsNumber(wcode) ? wcode->valueint : -1;
    out->current.wind_kmh = cJSON_IsNumber(wind) ? (float)wind->valuedouble : 0.0f;

    cJSON *times = cJSON_GetObjectItemCaseSensitive(daily, "time");
    cJSON *d_codes = cJSON_GetObjectItemCaseSensitive(daily, "weather_code");
    cJSON *d_max = cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_max");
    cJSON *d_min = cJSON_GetObjectItemCaseSensitive(daily, "temperature_2m_min");
    cJSON *d_prob = cJSON_GetObjectItemCaseSensitive(daily, "precipitation_probability_max");

    int count = cJSON_IsArray(times) ? cJSON_GetArraySize(times) : 0;
    if (count > WEATHER_FORECAST_DAYS) {
        count = WEATHER_FORECAST_DAYS;
    }
    out->day_count = count;

    for (int i = 0; i < count; i++) {
        cJSON *t_item = cJSON_GetArrayItem(times, i);
        cJSON *c_item = cJSON_GetArrayItem(d_codes, i);
        cJSON *mx_item = cJSON_GetArrayItem(d_max, i);
        cJSON *mn_item = cJSON_GetArrayItem(d_min, i);
        cJSON *pr_item = cJSON_GetArrayItem(d_prob, i);

        date_to_short_day(cJSON_IsString(t_item) ? t_item->valuestring : NULL, out->days[i].day_name);
        out->days[i].wmo_code = cJSON_IsNumber(c_item) ? c_item->valueint : -1;
        out->days[i].temp_max_c = cJSON_IsNumber(mx_item) ? (float)mx_item->valuedouble : 0.0f;
        out->days[i].temp_min_c = cJSON_IsNumber(mn_item) ? (float)mn_item->valuedouble : 0.0f;
        out->days[i].precip_prob_pct = cJSON_IsNumber(pr_item) ? pr_item->valueint : 0;
    }

    out->valid = true;
    cJSON_Delete(root);
    return true;
}

static bool fetch_weather_once(void)
{
#if CONFIG_WEATHER_ENABLED
    char url[320];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast"
             "?latitude=%s&longitude=%s"
             "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
             "&forecast_days=%d&timezone=auto",
             CONFIG_WEATHER_LATITUDE, CONFIG_WEATHER_LONGITUDE, WEATHER_FORECAST_DAYS);

    char *buf = malloc(WEATHER_HTTP_BUF_SIZE);
    if (!buf) {
        ESP_LOGE(TAG, "Out of memory for HTTP buffer");
        return false;
    }
    buf[0] = '\0';

    http_resp_t resp = { .buf = buf, .len = 0, .cap = WEATHER_HTTP_BUF_SIZE };
    esp_http_client_config_t cfg = {
        .url = url,
        .event_handler = http_event_handler,
        .user_data = &resp,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 10000,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        free(buf);
        return false;
    }

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200) {
        ESP_LOGW(TAG, "HTTP GET failed: err=%s status=%d", esp_err_to_name(err), status);
        free(buf);
        return false;
    }

    weather_data_t parsed = {0};
    bool ok = parse_open_meteo_json(buf, &parsed);
    free(buf);

    if (ok) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        uint32_t next_gen = s_data.generation + 1;
        s_data = parsed;
        s_data.generation = next_gen;
        xSemaphoreGive(s_lock);
        ESP_LOGI(TAG, "Updated: %.1f C, %d%% hum, %s (%d forecast days)",
                 parsed.current.temperature_c, parsed.current.humidity_pct,
                 weather_code_to_str(parsed.current.wmo_code), parsed.day_count);
    }
    return ok;
#else
    return false;
#endif
}

static void weather_task(void *arg)
{
    (void)arg;
    while (1) {
        if (s_ctx.wifi_ev) {
            xEventGroupWaitBits(s_ctx.wifi_ev, s_ctx.connected_bit, pdFALSE, pdTRUE, portMAX_DELAY);
        }

        if (fetch_weather_once()) {
#if CONFIG_WEATHER_ENABLED
            vTaskDelay(pdMS_TO_TICKS(CONFIG_WEATHER_UPDATE_INTERVAL_MIN * 60 * 1000));
#else
            vTaskDelay(pdMS_TO_TICKS(30 * 60 * 1000));
#endif
        } else {
            vTaskDelay(pdMS_TO_TICKS(WEATHER_RETRY_DELAY_S * 1000));
        }
    }
}

esp_err_t weather_service_start(EventGroupHandle_t wifi_event_group, EventBits_t connected_bit)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "no mem for mutex");
    }
    s_ctx.wifi_ev = wifi_event_group;
    s_ctx.connected_bit = connected_bit;

    BaseType_t ok = xTaskCreate(weather_task, "weather", 6144, NULL, 4, NULL);
    return ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

bool weather_service_get_data(weather_data_t *out)
{
    if (!out || !s_lock) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_data;
    xSemaphoreGive(s_lock);
    return out->valid;
}
