/*
 * Offline 300x150 equirectangular world map with device location marker.
 */
#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WORLD_MAP_WIDTH  300
#define WORLD_MAP_HEIGHT 150

/**
 * @brief Draw the world map with its top-left corner at (x, y) and mark (lat, lon).
 */
esp_err_t world_map_draw(int x, int y, float lat, float lon);

/**
 * @brief Get pointer to the rasterized 300x150 1-bit bitmap (38 bytes/row, MSB first).
 */
const uint8_t *world_map_get_bitmap(void);

#ifdef __cplusplus
}
#endif
