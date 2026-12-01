/*
 * Premium dark-mode Clock & Weather UI built with esp_lvgl_port (LVGL 9).
 * Layout reference: picture/mockup-display-tft.jpg (320x480 portrait).
 */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include "esp_check.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "lvgl.h"
#include "lcd_tft.h"
#include "weather_service.h"
#include "world_map.h"
#include "ui_weather.h"

static const char *TAG = "ui_weather";

/* Color palette matching mockup-display-tft.jpg */
#define COL_BG         lv_color_hex(0x0D0F12)
#define COL_CARD       lv_color_hex(0x171A1F)
#define COL_BORDER     lv_color_hex(0x2C313A)
#define COL_PILL       lv_color_hex(0x242830)
#define COL_TEXT_PRI   lv_color_hex(0xFFFFFF)
#define COL_TEXT_SEC   lv_color_hex(0x9AA0A6)
#define COL_TEXT_DIM   lv_color_hex(0x8E949E)
#define COL_GREEN      lv_color_hex(0x3FB950)
#define COL_BLUE_RAIN  lv_color_hex(0x58A6FF)
#define COL_BAR_TRACK  lv_color_hex(0x2A2F38)
#define COL_BAR_COLD   lv_color_hex(0x4FC3F7)
#define COL_BAR_WARM   lv_color_hex(0xFFB74D)
#define COL_SUN        lv_color_hex(0xFFD54F)
#define COL_CLOUD      lv_color_hex(0xCBD5E1)
#define COL_CLOUD_BACK lv_color_hex(0x94A3B8)
#define COL_BOLT       lv_color_hex(0xFFCA28)

static const char *const DAY_FULL[] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
};
static const char *const MON_SHORT[] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
};

typedef struct {
    lv_obj_t *lbl_day;
    lv_obj_t *icon_box;
    lv_obj_t *lbl_min;
    lv_obj_t *bar_fill;
    lv_obj_t *lbl_max;
    lv_obj_t *lbl_rain;
} forecast_row_ui_t;

static bool s_lvgl_inited = false;
static lv_display_t *s_disp = NULL;
static int s_last_min = -1;
static int s_last_mday = -1;
static int s_last_ntp = -1;

static lv_obj_t *s_lbl_date;
static lv_obj_t *s_dot_ntp;
static lv_obj_t *s_lbl_ntp;
static lv_obj_t *s_lbl_hm;
static lv_obj_t *s_lbl_sec;
static lv_obj_t *s_today_icon;
static lv_obj_t *s_lbl_temp;
static lv_obj_t *s_lbl_cond;
static lv_obj_t *s_lbl_hum;
static lv_obj_t *s_lbl_wind;
static lv_obj_t *s_today_temp_dot;
static forecast_row_ui_t s_rows[WEATHER_FORECAST_DAYS];

/* Page 2 (World Map) widgets */
static lv_obj_t *s_map_lbl_time;
static lv_obj_t *s_map_lbl_weather;
static uint8_t s_lv_map_buf[8 + ((WORLD_MAP_WIDTH + 7) / 8) * WORLD_MAP_HEIGHT];
static lv_image_dsc_t s_lv_map_dsc;
static bool s_lv_map_ready = false;

/* Helper: style a plain transparent container */
static lv_obj_t *create_plain_box(lv_obj_t *parent, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

/* Helper: draw a stylized weather icon inside `box` (works for both big 64x52 and small 24x20) */
static void build_weather_icon(lv_obj_t *box, int wmo_code, bool big)
{
    lv_obj_clean(box);
    const int s = big ? 2 : 1; // scale factor

    bool is_clear = (wmo_code == 0 || wmo_code == 1);
    bool is_partly = (wmo_code == 2);
    bool is_fog = (wmo_code == 45 || wmo_code == 48);
    bool is_rain = (wmo_code >= 51 && wmo_code <= 67) || (wmo_code >= 80 && wmo_code <= 82);
    bool is_storm = (wmo_code >= 95 && wmo_code <= 99);

    if (is_clear || is_partly) {
        lv_obj_t *sun = create_plain_box(box, 14 * s, 14 * s);
        lv_obj_set_style_bg_opa(sun, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(sun, COL_SUN, 0);
        lv_obj_set_style_radius(sun, LV_RADIUS_CIRCLE, 0);
        lv_obj_align(sun, LV_ALIGN_TOP_RIGHT, is_clear ? (-6 * s) : (-2 * s), is_clear ? (3 * s) : (1 * s));
    }

    if (is_fog) {
        for (int i = 0; i < 3; i++) {
            lv_obj_t *line = create_plain_box(box, (18 - i * 2) * s, 2 * s);
            lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(line, COL_CLOUD_BACK, 0);
            lv_obj_set_style_radius(line, LV_RADIUS_CIRCLE, 0);
            lv_obj_align(line, LV_ALIGN_TOP_MID, 0, (4 + i * 5) * s);
        }
        return;
    }

    if (!is_clear) {
        // Back puff
        lv_obj_t *c1 = create_plain_box(box, 12 * s, 12 * s);
        lv_obj_set_style_bg_opa(c1, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(c1, COL_CLOUD_BACK, 0);
        lv_obj_set_style_radius(c1, LV_RADIUS_CIRCLE, 0);
        lv_obj_align(c1, LV_ALIGN_TOP_LEFT, 9 * s, 2 * s);

        // Front puff
        lv_obj_t *c2 = create_plain_box(box, 12 * s, 12 * s);
        lv_obj_set_style_bg_opa(c2, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(c2, COL_CLOUD, 0);
        lv_obj_set_style_radius(c2, LV_RADIUS_CIRCLE, 0);
        lv_obj_align(c2, LV_ALIGN_TOP_LEFT, 4 * s, 4 * s);

        // Cloud base pill
        lv_obj_t *base = create_plain_box(box, 22 * s, 9 * s);
        lv_obj_set_style_bg_opa(base, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(base, COL_CLOUD, 0);
        lv_obj_set_style_radius(base, LV_RADIUS_CIRCLE, 0);
        lv_obj_align(base, LV_ALIGN_TOP_LEFT, 2 * s, 8 * s);
    }

    if (is_rain) {
        for (int i = 0; i < 3; i++) {
            lv_obj_t *drop = create_plain_box(box, 2 * s, 4 * s);
            lv_obj_set_style_bg_opa(drop, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(drop, COL_BLUE_RAIN, 0);
            lv_obj_set_style_radius(drop, LV_RADIUS_CIRCLE, 0);
            lv_obj_align(drop, LV_ALIGN_BOTTOM_LEFT, (5 + i * 6) * s, 0);
        }
    } else if (is_storm) {
        lv_obj_t *bolt = create_plain_box(box, 4 * s, 5 * s);
        lv_obj_set_style_bg_opa(bolt, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(bolt, COL_BOLT, 0);
        lv_obj_align(bolt, LV_ALIGN_BOTTOM_MID, 0, 0);
    }
}

static lv_obj_t *create_card(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_remove_style_all(card);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, w, h);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(card, COL_CARD, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, COL_BORDER, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

static lv_obj_t *create_pill(lv_obj_t *parent, int w, int h)
{
    lv_obj_t *pill = lv_obj_create(parent);
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, w, h);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(pill, COL_PILL, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
    return pill;
}

static void build_screen(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(scr, COL_BG, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* --- 1. Top Header (y = 10..34) --- */
    s_lbl_date = lv_label_create(scr);
    lv_obj_set_pos(s_lbl_date, 14, 14);
    lv_obj_set_style_text_font(s_lbl_date, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_lbl_date, COL_TEXT_SEC, 0);
    lv_label_set_text(s_lbl_date, "Tuesday, 1 Dec 2026");

    lv_obj_t *ntp_pill = create_pill(scr, 98, 24);
    lv_obj_set_pos(ntp_pill, 210, 10);

    s_dot_ntp = create_plain_box(ntp_pill, 8, 8);
    lv_obj_set_style_bg_opa(s_dot_ntp, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_dot_ntp, COL_TEXT_DIM, 0);
    lv_obj_set_style_radius(s_dot_ntp, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(s_dot_ntp, LV_ALIGN_LEFT_MID, 10, 0);

    s_lbl_ntp = lv_label_create(ntp_pill);
    lv_obj_set_style_text_font(s_lbl_ntp, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_lbl_ntp, COL_TEXT_SEC, 0);
    lv_label_set_text(s_lbl_ntp, "WIB • --");
    lv_obj_align(s_lbl_ntp, LV_ALIGN_LEFT_MID, 23, 0);

    /* --- 2. Hero Clock (y = 42..98) --- */
    s_lbl_hm = lv_label_create(scr);
    lv_obj_set_pos(s_lbl_hm, 42, 42);
    lv_obj_set_style_text_font(s_lbl_hm, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_lbl_hm, COL_TEXT_PRI, 0);
    lv_label_set_text(s_lbl_hm, "00:00");

    s_lbl_sec = lv_label_create(scr);
    lv_obj_set_pos(s_lbl_sec, 198, 56);
    lv_obj_set_style_text_font(s_lbl_sec, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(s_lbl_sec, COL_TEXT_DIM, 0);
    lv_label_set_text(s_lbl_sec, ":00");

    /* --- 3. Card 1: Today's Weather (y = 104..226, 300x122) --- */
    lv_obj_t *card_today = create_card(scr, 10, 104, 300, 122);

    lv_obj_t *lbl_loc = lv_label_create(card_today);
    lv_obj_set_pos(lbl_loc, 14, 10);
    lv_obj_set_style_text_font(lbl_loc, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl_loc, COL_TEXT_PRI, 0);
#if CONFIG_WEATHER_ENABLED
    lv_label_set_text(lbl_loc, CONFIG_WEATHER_LOCATION_NAME);
#else
    lv_label_set_text(lbl_loc, "Weather Off");
#endif

    s_today_icon = create_plain_box(card_today, 56, 48);
    lv_obj_set_pos(s_today_icon, 16, 46);
    build_weather_icon(s_today_icon, 3, true);

    s_lbl_temp = lv_label_create(card_today);
    lv_obj_set_pos(s_lbl_temp, 92, 40);
    lv_obj_set_style_text_font(s_lbl_temp, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(s_lbl_temp, COL_TEXT_PRI, 0);
    lv_label_set_text(s_lbl_temp, "--.-°");

    s_lbl_cond = lv_label_create(card_today);
    lv_obj_set_pos(s_lbl_cond, 188, 50);
    lv_obj_set_style_text_font(s_lbl_cond, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_lbl_cond, COL_TEXT_SEC, 0);
    lv_label_set_text(s_lbl_cond, "Waiting...");

    // Humidity pill
    lv_obj_t *pill_hum = create_pill(card_today, 82, 26);
    lv_obj_set_pos(pill_hum, 92, 84);
    lv_obj_t *drop_dot = create_plain_box(pill_hum, 8, 10);
    lv_obj_set_style_bg_opa(drop_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(drop_dot, COL_TEXT_SEC, 0);
    lv_obj_set_style_radius(drop_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_align(drop_dot, LV_ALIGN_LEFT_MID, 10, 0);
    s_lbl_hum = lv_label_create(pill_hum);
    lv_obj_set_style_text_font(s_lbl_hum, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_lbl_hum, COL_TEXT_PRI, 0);
    lv_label_set_text(s_lbl_hum, "--%");
    lv_obj_align(s_lbl_hum, LV_ALIGN_LEFT_MID, 24, 0);

    // Wind pill
    lv_obj_t *pill_wind = create_pill(card_today, 104, 26);
    lv_obj_set_pos(pill_wind, 182, 84);
    s_lbl_wind = lv_label_create(pill_wind);
    lv_obj_set_style_text_font(s_lbl_wind, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_lbl_wind, COL_TEXT_PRI, 0);
    lv_label_set_text(s_lbl_wind, "-- km/h");
    lv_obj_center(s_lbl_wind);

    /* --- 4. Card 2: 7-Day Forecast (y = 236..470, 300x234) --- */
    lv_obj_t *card_fc = create_card(scr, 10, 236, 300, 234);

    for (int i = 0; i < WEATHER_FORECAST_DAYS; i++) {
        const int ry = 10 + i * 31;
        forecast_row_ui_t *r = &s_rows[i];

        r->lbl_day = lv_label_create(card_fc);
        lv_obj_set_pos(r->lbl_day, 12, ry + 4);
        lv_obj_set_style_text_font(r->lbl_day, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(r->lbl_day, COL_TEXT_PRI, 0);
        lv_label_set_text(r->lbl_day, "---");

        r->icon_box = create_plain_box(card_fc, 26, 22);
        lv_obj_set_pos(r->icon_box, 52, ry + 1);

        r->lbl_min = lv_label_create(card_fc);
        lv_obj_set_pos(r->lbl_min, 86, ry + 4);
        lv_obj_set_style_text_font(r->lbl_min, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(r->lbl_min, COL_TEXT_PRI, 0);
        lv_label_set_text(r->lbl_min, "--°");

        // Gradient temperature bar track
        lv_obj_t *track = create_plain_box(card_fc, 74, 5);
        lv_obj_set_pos(track, 120, ry + 10);
        lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(track, COL_BAR_TRACK, 0);
        lv_obj_set_style_radius(track, LV_RADIUS_CIRCLE, 0);

        r->bar_fill = create_plain_box(track, 74, 5);
        lv_obj_set_pos(r->bar_fill, 0, 0);
        lv_obj_set_style_bg_opa(r->bar_fill, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(r->bar_fill, COL_BAR_COLD, 0);
        lv_obj_set_style_bg_grad_color(r->bar_fill, COL_BAR_WARM, 0);
        lv_obj_set_style_bg_grad_dir(r->bar_fill, LV_GRAD_DIR_HOR, 0);
        lv_obj_set_style_radius(r->bar_fill, LV_RADIUS_CIRCLE, 0);

        r->lbl_max = lv_label_create(card_fc);
        lv_obj_set_pos(r->lbl_max, 202, ry + 4);
        lv_obj_set_style_text_font(r->lbl_max, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(r->lbl_max, COL_TEXT_PRI, 0);
        lv_label_set_text(r->lbl_max, "--°");

        r->lbl_rain = lv_label_create(card_fc);
        lv_obj_set_pos(r->lbl_rain, 244, ry + 4);
        lv_obj_set_width(r->lbl_rain, 46);
        lv_obj_set_style_text_align(r->lbl_rain, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_style_text_font(r->lbl_rain, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(r->lbl_rain, COL_BLUE_RAIN, 0);
        lv_label_set_text(r->lbl_rain, "--%");
    }

    // Current-temperature white dot on today's (row 0) gradient bar
    s_today_temp_dot = create_plain_box(card_fc, 9, 9);
    lv_obj_set_style_bg_opa(s_today_temp_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_today_temp_dot, COL_TEXT_PRI, 0);
    lv_obj_set_style_border_width(s_today_temp_dot, 1, 0);
    lv_obj_set_style_border_color(s_today_temp_dot, COL_BG, 0);
    lv_obj_set_style_radius(s_today_temp_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_flag(s_today_temp_dot, LV_OBJ_FLAG_HIDDEN);
}

esp_err_t ui_weather_init(void)
{
    if (s_lvgl_inited) {
        return ESP_OK;
    }
    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), TAG, "lvgl_port_init failed");
    s_lvgl_inited = true;
    ESP_LOGI(TAG, "LVGL port initialized");
    return ESP_OK;
}

static esp_err_t ensure_lvgl_disp(void)
{
    ESP_RETURN_ON_FALSE(s_lvgl_inited, ESP_ERR_INVALID_STATE, TAG, "call ui_weather_init() first");
    if (s_disp != NULL) {
        return ESP_OK;
    }

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = lcd_tft_get_io(),
        .panel_handle = lcd_tft_get_panel(),
        .buffer_size = (uint32_t)lcd_tft_width() * 16, // matches lcd_tft max_transfer_sz (16 lines)
        .double_buffer = false,
        .hres = (uint32_t)lcd_tft_width(),
        .vres = (uint32_t)lcd_tft_height(),
        .monochrome = false,
#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
        .color_format = LV_COLOR_FORMAT_RGB888,
#else
        .color_format = LV_COLOR_FORMAT_RGB565,
#endif
        .rotation = {
#if CONFIG_LCD_TFT_SWAP_XY
            .swap_xy = true,
#else
            .swap_xy = false,
#endif
#if CONFIG_LCD_TFT_MIRROR_X
            .mirror_x = true,
#else
            .mirror_x = false,
#endif
#if CONFIG_LCD_TFT_MIRROR_Y
            .mirror_y = true,
#else
            .mirror_y = false,
#endif
        },
        .flags = {
#if CONFIG_LCD_TFT_CONTROLLER_ILI9488
            .buff_dma = false,
#else
            .buff_dma = true,
            .swap_bytes = true,
#endif
        },
    };

    s_disp = lvgl_port_add_disp(&disp_cfg);
    ESP_RETURN_ON_FALSE(s_disp != NULL, ESP_ERR_NO_MEM, TAG, "lvgl_port_add_disp failed");
    return ESP_OK;
}

esp_err_t ui_weather_enter(const struct tm *t, bool ntp_synced, const weather_data_t *w)
{
    ESP_RETURN_ON_ERROR(ensure_lvgl_disp(), TAG, "ensure_lvgl_disp failed");

    s_last_min = -1;
    s_last_mday = -1;
    s_last_ntp = -1;
    s_map_lbl_time = NULL;
    s_map_lbl_weather = NULL;

    lvgl_port_lock(0);
    lv_obj_clean(lv_screen_active());
    build_screen();
    lvgl_port_unlock();

    if (t) {
        ui_weather_update_time(t, ntp_synced);
    }
    if (w && w->valid) {
        ui_weather_update_weather(w);
    }
    return ESP_OK;
}

void ui_weather_exit(void)
{
    if (s_disp) {
        lvgl_port_remove_disp(s_disp);
        s_disp = NULL;
    }
    s_last_min = -1;
    s_last_mday = -1;
    s_last_ntp = -1;
    s_map_lbl_time = NULL;
    s_map_lbl_weather = NULL;
    lcd_tft_restore_io_cb();
}

void ui_weather_update_time(const struct tm *t, bool ntp_synced)
{
    if (!s_disp || !t) {
        return;
    }
    char sec_buf[8];
    snprintf(sec_buf, sizeof(sec_buf), ":%02d", t->tm_sec);

    lvgl_port_lock(0);
    lv_label_set_text(s_lbl_sec, sec_buf);

    if (t->tm_min != s_last_min) {
        s_last_min = t->tm_min;
        char hm_buf[8];
        snprintf(hm_buf, sizeof(hm_buf), "%02d:%02d", t->tm_hour, t->tm_min);
        lv_label_set_text(s_lbl_hm, hm_buf);
    }

    if (t->tm_mday != s_last_mday) {
        s_last_mday = t->tm_mday;
        char date_buf[32];
        snprintf(date_buf, sizeof(date_buf), "%s, %d %s %d",
                 DAY_FULL[t->tm_wday], t->tm_mday, MON_SHORT[t->tm_mon], t->tm_year + 1900);
        lv_label_set_text(s_lbl_date, date_buf);
    }

    int ntp_int = ntp_synced ? 1 : 0;
    if (ntp_int != s_last_ntp) {
        s_last_ntp = ntp_int;
        char tz_buf[8], ntp_buf[20];
        strftime(tz_buf, sizeof(tz_buf), "%Z", t);
        snprintf(ntp_buf, sizeof(ntp_buf), "%s • %s", tz_buf, ntp_synced ? "NTP" : "LOC");
        lv_label_set_text(s_lbl_ntp, ntp_buf);
        lv_obj_set_style_bg_color(s_dot_ntp, ntp_synced ? COL_GREEN : COL_TEXT_DIM, 0);
    }
    lvgl_port_unlock();
}

void ui_weather_update_weather(const weather_data_t *w)
{
    if (!s_disp || !w || !w->valid) {
        return;
    }

    char temp_buf[16], hum_buf[12], wind_buf[16];
    snprintf(temp_buf, sizeof(temp_buf), "%.1f°", w->current.temperature_c);
    snprintf(hum_buf, sizeof(hum_buf), "%d%%", w->current.humidity_pct);
    snprintf(wind_buf, sizeof(wind_buf), "%.0f km/h", w->current.wind_kmh);

    // Compute weekly min/max for proportional temperature bars
    float week_min = 100.0f, week_max = -100.0f;
    for (int i = 0; i < w->day_count; i++) {
        if (w->days[i].temp_min_c < week_min) week_min = w->days[i].temp_min_c;
        if (w->days[i].temp_max_c > week_max) week_max = w->days[i].temp_max_c;
    }
    float span = week_max - week_min;
    if (span < 1.0f) span = 1.0f;

    lvgl_port_lock(0);
    build_weather_icon(s_today_icon, w->current.wmo_code, true);
    lv_label_set_text(s_lbl_temp, temp_buf);
    lv_label_set_text(s_lbl_cond, weather_code_to_str(w->current.wmo_code));
    lv_label_set_text(s_lbl_hum, hum_buf);
    lv_label_set_text(s_lbl_wind, wind_buf);

    for (int i = 0; i < w->day_count && i < WEATHER_FORECAST_DAYS; i++) {
        const weather_day_t *d = &w->days[i];
        forecast_row_ui_t *r = &s_rows[i];
        char b_min[12], b_max[12], b_rain[12];
        snprintf(b_min, sizeof(b_min), "%d°", (int)lroundf(d->temp_min_c));
        snprintf(b_max, sizeof(b_max), "%d°", (int)lroundf(d->temp_max_c));
        snprintf(b_rain, sizeof(b_rain), "%d%%", d->precip_prob_pct);

        lv_label_set_text(r->lbl_day, d->day_name);
        build_weather_icon(r->icon_box, d->wmo_code, false);
        lv_label_set_text(r->lbl_min, b_min);
        lv_label_set_text(r->lbl_max, b_max);
        lv_label_set_text(r->lbl_rain, b_rain);

        int bx = (int)(((d->temp_min_c - week_min) / span) * 74.0f);
        int bw = (int)(((d->temp_max_c - d->temp_min_c) / span) * 74.0f);
        if (bw < 14) bw = 14;
        if (bx + bw > 74) bx = 74 - bw;
        if (bx < 0) bx = 0;
        lv_obj_set_pos(r->bar_fill, bx, 0);
        lv_obj_set_width(r->bar_fill, bw);

        if (i == 0 && s_today_temp_dot) {
            int dot_x = (int)(((w->current.temperature_c - week_min) / span) * 74.0f);
            if (dot_x < bx) dot_x = bx;
            if (dot_x > bx + bw) dot_x = bx + bw;
            // Track is at x=120, y=20 (height 5 -> center y=22); center 9x9 dot at (120+dot_x, 22)
            lv_obj_set_pos(s_today_temp_dot, 120 + dot_x - 4, 18);
            lv_obj_clear_flag(s_today_temp_dot, LV_OBJ_FLAG_HIDDEN);
        }
    }
    lvgl_port_unlock();
}

/* ------------------------------------------------------------------------- */
/* Page 2: World Map (LVGL Dark Theme + Montserrat)                          */
/* ------------------------------------------------------------------------- */

static void init_lv_map_dsc(void)
{
    if (s_lv_map_ready) {
        return;
    }
    const size_t row_bytes = (WORLD_MAP_WIDTH + 7) / 8;
    const size_t img_bytes = row_bytes * WORLD_MAP_HEIGHT;

    // LVGL 9 I1 palette: 2 x BGRA32 entries prepended to 1-bit pixel data
    // Index 0 = Ocean (#0E1A30 -> B=0x30, G=0x1A, R=0x0E, A=0xFF)
    s_lv_map_buf[0] = 0x30; s_lv_map_buf[1] = 0x1A; s_lv_map_buf[2] = 0x0E; s_lv_map_buf[3] = 0xFF;
    // Index 1 = Land (#2E8B57 -> B=0x57, G=0x8B, R=0x2E, A=0xFF)
    s_lv_map_buf[4] = 0x57; s_lv_map_buf[5] = 0x8B; s_lv_map_buf[6] = 0x2E; s_lv_map_buf[7] = 0xFF;

    memcpy(s_lv_map_buf + 8, world_map_get_bitmap(), img_bytes);

    memset(&s_lv_map_dsc, 0, sizeof(s_lv_map_dsc));
    s_lv_map_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_lv_map_dsc.header.cf = LV_COLOR_FORMAT_I1;
    s_lv_map_dsc.header.w = WORLD_MAP_WIDTH;
    s_lv_map_dsc.header.h = WORLD_MAP_HEIGHT;
    s_lv_map_dsc.header.stride = (uint32_t)row_bytes;
    s_lv_map_dsc.data_size = (uint32_t)(8 + img_bytes);
    s_lv_map_dsc.data = s_lv_map_buf;
    s_lv_map_ready = true;
}

esp_err_t ui_map_enter(const struct tm *t, const weather_data_t *w)
{
    ESP_RETURN_ON_ERROR(ensure_lvgl_disp(), TAG, "ensure_lvgl_disp failed");
    init_lv_map_dsc();

#if CONFIG_WEATHER_ENABLED
    const float lat = strtof(CONFIG_WEATHER_LATITUDE, NULL);
    const float lon = strtof(CONFIG_WEATHER_LONGITUDE, NULL);
    const char *loc_name = CONFIG_WEATHER_LOCATION_NAME;
#else
    const float lat = -7.76607f;
    const float lon = 110.33558f;
    const char *loc_name = "Yogyakarta";
#endif

    lvgl_port_lock(0);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    lv_obj_remove_style_all(scr);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(scr, COL_BG, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    /* --- Top Header --- */
    lv_obj_t *lbl_title = lv_label_create(scr);
    lv_obj_set_pos(lbl_title, 14, 14);
    lv_obj_set_style_text_font(lbl_title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_title, COL_TEXT_SEC, 0);
    lv_label_set_text(lbl_title, "Device Location");

    lv_obj_t *time_pill = create_pill(scr, 92, 24);
    lv_obj_set_pos(time_pill, 216, 10);
    s_map_lbl_time = lv_label_create(time_pill);
    lv_obj_set_style_text_font(s_map_lbl_time, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_map_lbl_time, COL_TEXT_PRI, 0);
    lv_label_set_text(s_map_lbl_time, "--:--:--");
    lv_obj_center(s_map_lbl_time);

    /* --- Map Card (y = 44..210, 304x166) --- */
    lv_obj_t *card_map = create_card(scr, 8, 44, 304, 166);
    lv_obj_t *img = lv_image_create(card_map);
    lv_image_set_src(img, &s_lv_map_dsc);
    lv_obj_set_pos(img, 1, 7);

    // Subtle equator & prime meridian lines
    lv_obj_t *eq = create_plain_box(card_map, WORLD_MAP_WIDTH, 1);
    lv_obj_set_pos(eq, 1, 7 + WORLD_MAP_HEIGHT / 2);
    lv_obj_set_style_bg_opa(eq, LV_OPA_40, 0);
    lv_obj_set_style_bg_color(eq, COL_BORDER, 0);

    lv_obj_t *pm = create_plain_box(card_map, 1, WORLD_MAP_HEIGHT);
    lv_obj_set_pos(pm, 1 + WORLD_MAP_WIDTH / 2, 7);
    lv_obj_set_style_bg_opa(pm, LV_OPA_40, 0);
    lv_obj_set_style_bg_color(pm, COL_BORDER, 0);

    // Device location pin marker
    int px = 1 + (int)(((lon + 180.0f) / 360.0f) * (float)WORLD_MAP_WIDTH);
    int py = 7 + (int)(((90.0f - lat) / 180.0f) * (float)WORLD_MAP_HEIGHT);

    lv_obj_t *ring = create_plain_box(card_map, 15, 15);
    lv_obj_set_pos(ring, px - 7, py - 7);
    lv_obj_set_style_bg_opa(ring, LV_OPA_30, 0);
    lv_obj_set_style_bg_color(ring, lv_color_hex(0xFF453A), 0);
    lv_obj_set_style_border_width(ring, 1, 0);
    lv_obj_set_style_border_color(ring, COL_SUN, 0);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);

    lv_obj_t *pin = create_plain_box(card_map, 7, 7);
    lv_obj_set_pos(pin, px - 3, py - 3);
    lv_obj_set_style_bg_opa(pin, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(pin, lv_color_hex(0xFF453A), 0);
    lv_obj_set_style_border_width(pin, 1, 0);
    lv_obj_set_style_border_color(pin, COL_TEXT_PRI, 0);
    lv_obj_set_style_radius(pin, LV_RADIUS_CIRCLE, 0);

    /* --- Info Card (y = 222..414, 300x192) --- */
    lv_obj_t *card_info = create_card(scr, 10, 222, 300, 192);

    lv_obj_t *lbl_loc = lv_label_create(card_info);
    lv_obj_set_style_text_font(lbl_loc, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(lbl_loc, COL_TEXT_PRI, 0);
    lv_label_set_text(lbl_loc, loc_name);
    lv_obj_align(lbl_loc, LV_ALIGN_TOP_MID, 0, 18);

    char buf[40];
    lv_obj_t *pill_lat = create_pill(card_info, 130, 30);
    lv_obj_set_pos(pill_lat, 14, 58);
    lv_obj_t *lbl_lat = lv_label_create(pill_lat);
    lv_obj_set_style_text_font(lbl_lat, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_lat, COL_TEXT_SEC, 0);
    snprintf(buf, sizeof(buf), "Lat %.4f", lat);
    lv_label_set_text(lbl_lat, buf);
    lv_obj_center(lbl_lat);

    lv_obj_t *pill_lon = create_pill(card_info, 130, 30);
    lv_obj_set_pos(pill_lon, 156, 58);
    lv_obj_t *lbl_lon = lv_label_create(pill_lon);
    lv_obj_set_style_text_font(lbl_lon, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_lon, COL_TEXT_SEC, 0);
    snprintf(buf, sizeof(buf), "Lon %.4f", lon);
    lv_label_set_text(lbl_lon, buf);
    lv_obj_center(lbl_lon);

    lv_obj_t *pill_w = create_pill(card_info, 272, 36);
    lv_obj_set_pos(pill_w, 14, 106);
    s_map_lbl_weather = lv_label_create(pill_w);
    lv_obj_set_style_text_font(s_map_lbl_weather, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_map_lbl_weather, COL_BAR_WARM, 0);
    lv_label_set_text(s_map_lbl_weather, "Waiting for weather...");
    lv_obj_center(s_map_lbl_weather);

    /* --- Footer Hint --- */
    lv_obj_t *lbl_hint = lv_label_create(scr);
    lv_obj_set_style_text_font(lbl_hint, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_hint, COL_TEXT_DIM, 0);
    lv_label_set_text(lbl_hint, "Press Btn • Flappy Bird");
    lv_obj_align(lbl_hint, LV_ALIGN_BOTTOM_MID, 0, -18);

    lvgl_port_unlock();

    if (t) {
        ui_map_update_time(t);
    }
    if (w && w->valid) {
        ui_map_update_weather(w);
    }
    return ESP_OK;
}

void ui_map_update_time(const struct tm *t)
{
    if (!s_disp || !s_map_lbl_time || !t) {
        return;
    }
    char buf[12];
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d", t->tm_hour, t->tm_min, t->tm_sec);
    lvgl_port_lock(0);
    lv_label_set_text(s_map_lbl_time, buf);
    lvgl_port_unlock();
}

void ui_map_update_weather(const weather_data_t *w)
{
    if (!s_disp || !s_map_lbl_weather || !w || !w->valid) {
        return;
    }
    char buf[40];
    snprintf(buf, sizeof(buf), "%.1f° • %s • %d%%",
             w->current.temperature_c, weather_code_to_str(w->current.wmo_code), w->current.humidity_pct);
    lvgl_port_lock(0);
    lv_label_set_text(s_map_lbl_weather, buf);
    lvgl_port_unlock();
}
