/*
 * Offline 300x150 equirectangular world map with device location marker.
 */
#pragma once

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

#ifdef __cplusplus
}
#endif
