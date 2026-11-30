/*
 * Flappy Bird mini-game for lcd_tft (dirty-rectangle SPI rendering).
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Enter/reset the Flappy Bird page and draw the initial scene.
 */
void flappy_bird_enter(void);

/**
 * @brief Advance the game by one frame (~30 ms).
 *
 * @param flap_edge True on the frame the flap/start/retry button is newly pressed.
 */
void flappy_bird_update(bool flap_edge);

#ifdef __cplusplus
}
#endif
