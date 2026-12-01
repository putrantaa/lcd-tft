/*
 * Offline 300x150 equirectangular world map with device location marker.
 * Rasterizes continent and major island polygons once into a 1-bit bitmap (~5.7 KB).
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "lcd_tft.h"
#include "world_map.h"

#define MAP_ROW_BYTES     ((WORLD_MAP_WIDTH + 7) / 8)
#define MAP_COLOR_OCEAN   LCD_TFT_RGB565(8, 24, 64)
#define MAP_COLOR_LAND    LCD_TFT_RGB565(34, 139, 87)
#define MAP_COLOR_GRID    LCD_TFT_RGB565(36, 56, 96)
#define MAP_COLOR_BORDER  LCD_TFT_COLOR_GRAY

typedef struct {
    int16_t lon;
    int16_t lat;
} map_pt_t;

typedef struct {
    const map_pt_t *pts;
    int count;
} map_poly_t;

static const map_pt_t poly_na[] = {
    {-168,66},{-160,71},{-135,69},{-120,69},{-95,69},{-82,63},{-78,52},{-64,60},
    {-55,52},{-66,44},{-75,35},{-81,25},{-83,30},{-90,29},{-97,26},{-97,19},
    {-87,21},{-83,10},{-78,8},{-85,11},{-92,15},{-105,20},{-112,28},{-117,32},
    {-124,42},{-125,49},{-138,59},{-152,60},{-165,60}
};
static const map_pt_t poly_gl[] = {
    {-52,60},{-42,60},{-22,70},{-18,81},{-45,83},{-68,77},{-55,68}
};
static const map_pt_t poly_sa[] = {
    {-81,5},{-75,11},{-62,10},{-50,0},{-35,-6},{-38,-14},{-42,-23},
    {-53,-34},{-65,-42},{-68,-55},{-74,-52},{-72,-35},{-71,-18},{-81,-5}
};
static const map_pt_t poly_eu[] = {
    {-10,36},{-9,43},{-2,43},{-5,48},{2,51},{8,54},{10,58},{5,61},{15,69},
    {30,70},{42,67},{60,68},{60,50},{45,45},{30,46},{24,38},{16,38},{12,44},{5,43},{-5,36}
};
static const map_pt_t poly_uk[] = {{-6,50},{2,51},{1,58},{-6,58}};
static const map_pt_t poly_af[] = {
    {-17,15},{-13,28},{-6,36},{10,37},{12,33},{25,32},{33,31},{43,12},
    {51,11},{41,-2},{40,-15},{33,-26},{20,-35},{15,-26},{12,-6},{8,4},{-8,5}
};
static const map_pt_t poly_mg[] = {{44,-25},{47,-25},{50,-13},{47,-13}};
static const map_pt_t poly_as[] = {
    {27,41},{40,42},{50,40},{60,50},{60,68},{90,73},{130,72},{170,66},{162,55},
    {140,54},{135,43},{129,35},{121,39},{122,31},{114,22},{108,16},{105,10},
    {100,14},{98,16},{90,22},{80,8},{72,21},{66,25},{56,26},{50,30},{59,22},
    {52,15},{44,13},{35,30},{36,37}
};
static const map_pt_t poly_my[] = {{100,14},{103,12},{104,1},{101,3},{99,8}};
static const map_pt_t poly_jp[] = {{130,31},{135,34},{141,38},{145,44},{140,42},{136,36},{130,33}};
static const map_pt_t poly_ph[] = {{120,18},{123,14},{126,7},{122,7},{120,14}};
static const map_pt_t poly_su[] = {{95,5},{99,3},{105,-5},{104,-6},{99,-1},{95,4}};
static const map_pt_t poly_jv[] = {{105,-6},{114,-7},{114,-9},{106,-7}};
static const map_pt_t poly_bo[] = {{109,1},{115,5},{119,5},{117,-3},{111,-3}};
static const map_pt_t poly_sl[] = {{119,1},{125,1},{123,-5},{119,-5}};
static const map_pt_t poly_ng[] = {{131,-2},{141,-3},{150,-10},{145,-9},{135,-5}};
static const map_pt_t poly_au[] = {
    {114,-22},{122,-17},{131,-12},{136,-12},{142,-11},{149,-20},
    {153,-28},{150,-37},{140,-38},{130,-32},{115,-34},{113,-26}
};
static const map_pt_t poly_nz[] = {{167,-46},{173,-41},{178,-37},{174,-35},{170,-42}};

#define POLY(arr) { arr, (int)(sizeof(arr) / sizeof(arr[0])) }

static const map_poly_t s_polys[] = {
    POLY(poly_na), POLY(poly_gl), POLY(poly_sa), POLY(poly_eu), POLY(poly_uk),
    POLY(poly_af), POLY(poly_mg), POLY(poly_as), POLY(poly_my), POLY(poly_jp),
    POLY(poly_ph), POLY(poly_su), POLY(poly_jv), POLY(poly_bo), POLY(poly_sl),
    POLY(poly_ng), POLY(poly_au), POLY(poly_nz),
};

static uint8_t s_map_bitmap[MAP_ROW_BYTES * WORLD_MAP_HEIGHT];
static bool s_map_ready = false;

static bool point_in_poly(float lon, float lat, const map_poly_t *p)
{
    bool inside = false;
    int j = p->count - 1;
    for (int i = 0; i < p->count; i++) {
        float xi = (float)p->pts[i].lon;
        float yi = (float)p->pts[i].lat;
        float xj = (float)p->pts[j].lon;
        float yj = (float)p->pts[j].lat;
        if (((yi > lat) != (yj > lat)) &&
            (lon < (xj - xi) * (lat - yi) / (yj - yi) + xi)) {
            inside = !inside;
        }
        j = i;
    }
    return inside;
}

static void build_map_bitmap(void)
{
    if (s_map_ready) {
        return;
    }
    memset(s_map_bitmap, 0, sizeof(s_map_bitmap));
    const int num_polys = (int)(sizeof(s_polys) / sizeof(s_polys[0]));

    for (int y = 0; y < WORLD_MAP_HEIGHT; y++) {
        float lat = 90.0f - ((float)y + 0.5f) * (180.0f / (float)WORLD_MAP_HEIGHT);
        uint8_t *row = s_map_bitmap + y * MAP_ROW_BYTES;
        for (int x = 0; x < WORLD_MAP_WIDTH; x++) {
            float lon = -180.0f + ((float)x + 0.5f) * (360.0f / (float)WORLD_MAP_WIDTH);
            for (int k = 0; k < num_polys; k++) {
                if (point_in_poly(lon, lat, &s_polys[k])) {
                    row[x >> 3] |= (uint8_t)(0x80u >> (x & 7));
                    break;
                }
            }
        }
    }
    s_map_ready = true;
}

const uint8_t *world_map_get_bitmap(void)
{
    build_map_bitmap();
    return s_map_bitmap;
}

esp_err_t world_map_draw(int x, int y, float lat, float lon)
{
    build_map_bitmap();

    // Draw outer border
    lcd_tft_fill_rect(x - 1, y - 1, WORLD_MAP_WIDTH + 2, 1, MAP_COLOR_BORDER);
    lcd_tft_fill_rect(x - 1, y + WORLD_MAP_HEIGHT, WORLD_MAP_WIDTH + 2, 1, MAP_COLOR_BORDER);
    lcd_tft_fill_rect(x - 1, y, 1, WORLD_MAP_HEIGHT, MAP_COLOR_BORDER);
    lcd_tft_fill_rect(x + WORLD_MAP_WIDTH, y, 1, WORLD_MAP_HEIGHT, MAP_COLOR_BORDER);

    // Draw 1-bit world map bitmap
    esp_err_t ret = lcd_tft_draw_bitmap_1bit(x, y, WORLD_MAP_WIDTH, WORLD_MAP_HEIGHT,
                                             s_map_bitmap, MAP_COLOR_LAND, MAP_COLOR_OCEAN);
    if (ret != ESP_OK) {
        return ret;
    }

    // Equator (lat = 0) & Prime Meridian (lon = 0) subtle lines
    lcd_tft_fill_rect(x, y + WORLD_MAP_HEIGHT / 2, WORLD_MAP_WIDTH, 1, MAP_COLOR_GRID);
    lcd_tft_fill_rect(x + WORLD_MAP_WIDTH / 2, y, 1, WORLD_MAP_HEIGHT, MAP_COLOR_GRID);

    // Project (lat, lon) to equirectangular pixel coordinates
    if (lon < -180.0f) lon = -180.0f;
    if (lon > 180.0f) lon = 180.0f;
    if (lat < -90.0f) lat = -90.0f;
    if (lat > 90.0f) lat = 90.0f;

    int px = x + (int)(((lon + 180.0f) / 360.0f) * (float)WORLD_MAP_WIDTH);
    int py = y + (int)(((90.0f - lat) / 180.0f) * (float)WORLD_MAP_HEIGHT);

    // High-contrast crosshair + marker pin
    lcd_tft_fill_rect(px - 8, py, 17, 1, LCD_TFT_COLOR_YELLOW);
    lcd_tft_fill_rect(px, py - 8, 1, 17, LCD_TFT_COLOR_YELLOW);
    lcd_tft_fill_rect(px - 3, py - 3, 7, 7, LCD_TFT_COLOR_RED);
    lcd_tft_fill_rect(px - 1, py - 1, 3, 3, LCD_TFT_COLOR_WHITE);

    return ESP_OK;
}
