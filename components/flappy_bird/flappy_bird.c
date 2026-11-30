/*
 * Flappy Bird mini-game for lcd_tft (dirty-rectangle SPI rendering).
 */
#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include "esp_random.h"
#include "lcd_tft.h"
#include "flappy_bird.h"

#define HUD_H         32
#define GROUND_H      40
#define BIRD_W        18
#define BIRD_H        14
#define PIPE_W        36
#define PIPE_GAP      120
#define PIPE_SPEED    4
#define NUM_PIPES     2

#define GRAVITY       0.55f
#define FLAP_VEL      -7.2f
#define MAX_FALL_VEL  9.0f

#define COL_HUD       LCD_TFT_RGB565(12, 24, 56)
#define COL_SKY       LCD_TFT_RGB565(64, 180, 255)
#define COL_GRASS     LCD_TFT_RGB565(46, 184, 46)
#define COL_GROUND    LCD_TFT_RGB565(160, 110, 50)
#define COL_PIPE      LCD_TFT_RGB565(34, 168, 56)
#define COL_PIPE_DARK LCD_TFT_RGB565(20, 120, 36)
#define COL_BIRD      LCD_TFT_COLOR_YELLOW
#define COL_BEAK      LCD_TFT_COLOR_ORANGE

typedef enum {
    GAME_READY = 0,
    GAME_PLAYING,
    GAME_OVER,
} game_state_t;

typedef struct {
    int x;
    int gap_y;     // top of the gap
    bool scored;
} pipe_t;

static game_state_t s_state = GAME_READY;
static int s_bird_x;
static float s_bird_y;
static float s_bird_vy;
static int s_prev_bird_y;
static pipe_t s_pipes[NUM_PIPES];
static int s_score = 0;
static int s_best = 0;

static int play_top(void)    { return HUD_H; }
static int play_bottom(void) { return lcd_tft_height() - GROUND_H; }

static int random_gap_y(void)
{
    int min_y = play_top() + 36;
    int max_y = play_bottom() - PIPE_GAP - 36;
    if (max_y <= min_y) {
        return min_y;
    }
    return min_y + (int)(esp_random() % (uint32_t)(max_y - min_y));
}

static void draw_hud(void)
{
    const int sw = lcd_tft_width();
    char buf[24];
    lcd_tft_fill_rect(0, 0, sw, HUD_H, COL_HUD);

    snprintf(buf, sizeof(buf), "SCORE:%d", s_score);
    lcd_tft_draw_string(10, 8, buf, 2, LCD_TFT_COLOR_WHITE, COL_HUD);

    snprintf(buf, sizeof(buf), "BEST:%d", s_best);
    int bw = lcd_tft_text_width(buf, 2);
    lcd_tft_draw_string(sw - bw - 8, 8, buf, 2, LCD_TFT_COLOR_YELLOW, COL_HUD);
}

static void draw_ground(void)
{
    const int sw = lcd_tft_width();
    const int gy = play_bottom();
    lcd_tft_fill_rect(0, gy, sw, 6, COL_GRASS);
    lcd_tft_fill_rect(0, gy + 6, sw, GROUND_H - 6, COL_GROUND);

    const char *hint = "Short:Flap | Hold:Page";
    int hw = lcd_tft_text_width(hint, 2) - 2;
    int hx = (sw - hw) / 2;
    if (hx < 2) hx = 2;
    lcd_tft_draw_string(hx, gy + 14, hint, 2, LCD_TFT_COLOR_WHITE, COL_GROUND);
}

static void draw_bird(int x, int y)
{
    // Body
    lcd_tft_fill_rect(x, y, BIRD_W - 3, BIRD_H, COL_BIRD);
    // Wing accent
    lcd_tft_fill_rect(x + 2, y + 6, 7, 4, COL_BEAK);
    // Eye
    lcd_tft_fill_rect(x + 9, y + 2, 5, 5, LCD_TFT_COLOR_WHITE);
    lcd_tft_fill_rect(x + 12, y + 3, 2, 3, LCD_TFT_COLOR_BLACK);
    // Beak
    lcd_tft_fill_rect(x + BIRD_W - 3, y + 6, 4, 4, COL_BEAK);
}

static void erase_bird(int x, int y)
{
    lcd_tft_fill_rect(x, y, BIRD_W + 1, BIRD_H, COL_SKY);
}

static void draw_pipe_full(const pipe_t *p)
{
    const int pt = play_top();
    const int pb = play_bottom();
    int top_h = p->gap_y - pt;
    int bot_y = p->gap_y + PIPE_GAP;
    int bot_h = pb - bot_y;

    if (top_h > 0) {
        lcd_tft_fill_rect(p->x, pt, PIPE_W, top_h, COL_PIPE);
        if (top_h > 10) {
            lcd_tft_fill_rect(p->x, p->gap_y - 8, PIPE_W, 8, COL_PIPE_DARK);
        }
    }
    if (bot_h > 0) {
        lcd_tft_fill_rect(p->x, bot_y, PIPE_W, bot_h, COL_PIPE);
        if (bot_h > 10) {
            lcd_tft_fill_rect(p->x, bot_y, PIPE_W, 8, COL_PIPE_DARK);
        }
    }
}

/* Incrementally shift pipe left by PIPE_SPEED pixels with minimal SPI traffic */
static void scroll_pipe(pipe_t *p)
{
    const int pt = play_top();
    const int pb = play_bottom();
    const int old_x = p->x;
    p->x -= PIPE_SPEED;

    int top_h = p->gap_y - pt;
    int bot_y = p->gap_y + PIPE_GAP;
    int bot_h = pb - bot_y;

    // Erase trailing strip on the right edge
    int erase_x = p->x + PIPE_W;
    if (erase_x < lcd_tft_width() && erase_x + PIPE_SPEED > 0) {
        if (top_h > 0) lcd_tft_fill_rect(erase_x, pt, PIPE_SPEED, top_h, COL_SKY);
        if (bot_h > 0) lcd_tft_fill_rect(erase_x, bot_y, PIPE_SPEED, bot_h, COL_SKY);
    }

    // Draw newly exposed leading strip on the left edge
    if (p->x < lcd_tft_width() && p->x + PIPE_SPEED > 0) {
        if (top_h > 0) {
            lcd_tft_fill_rect(p->x, pt, PIPE_SPEED, top_h, COL_PIPE);
            if (top_h > 10) lcd_tft_fill_rect(p->x, p->gap_y - 8, PIPE_SPEED, 8, COL_PIPE_DARK);
        }
        if (bot_h > 0) {
            lcd_tft_fill_rect(p->x, bot_y, PIPE_SPEED, bot_h, COL_PIPE);
            if (bot_h > 10) lcd_tft_fill_rect(p->x, bot_y, PIPE_SPEED, 8, COL_PIPE_DARK);
        }
    }

    // Recycle pipe once completely off the left edge
    if (old_x + PIPE_W <= 0) {
        int max_x = 0;
        for (int i = 0; i < NUM_PIPES; i++) {
            if (s_pipes[i].x > max_x) {
                max_x = s_pipes[i].x;
            }
        }
        int spacing = lcd_tft_width() / 2 + 24;
        if (spacing < PIPE_W + 120) spacing = PIPE_W + 120;
        p->x = max_x + spacing;
        if (p->x < lcd_tft_width()) p->x = lcd_tft_width();
        p->gap_y = random_gap_y();
        p->scored = false;
    }
}

static void draw_center_banner(int y, const char *text, uint8_t scale, uint16_t fg, uint16_t bg)
{
    const int sw = lcd_tft_width();
    int tw = lcd_tft_text_width(text, scale) - scale;
    int tx = (sw - tw) / 2;
    if (tx < 0) tx = 0;
    lcd_tft_draw_string(tx, y, text, scale, fg, bg);
}

static void reset_round(void)
{
    const int sw = lcd_tft_width();
    const int pt = play_top();
    const int pb = play_bottom();

    s_score = 0;
    s_bird_x = sw / 4;
    s_bird_y = (float)(pt + (pb - pt) / 2 - BIRD_H / 2);
    s_prev_bird_y = (int)s_bird_y;
    s_bird_vy = 0.0f;

    int spacing = sw / 2 + 24;
    if (spacing < PIPE_W + 120) spacing = PIPE_W + 120;
    for (int i = 0; i < NUM_PIPES; i++) {
        s_pipes[i].x = sw + 40 + i * spacing;
        s_pipes[i].gap_y = random_gap_y();
        s_pipes[i].scored = false;
    }

    draw_hud();
    lcd_tft_fill_rect(0, pt, sw, pb - pt, COL_SKY);
    draw_ground();
    draw_bird(s_bird_x, (int)s_bird_y);
}

void flappy_bird_enter(void)
{
    s_state = GAME_READY;
    reset_round();
    draw_center_banner(play_top() + 50, "FLAPPY BIRD", 3, LCD_TFT_COLOR_YELLOW, COL_SKY);
    draw_center_banner(play_top() + 92, "Press Btn to Play", 2, LCD_TFT_COLOR_WHITE, COL_SKY);
}

static void show_game_over(void)
{
    const int sw = lcd_tft_width();
    const int cy = play_top() + (play_bottom() - play_top()) / 2 - 44;
    lcd_tft_fill_rect(28, cy, sw - 56, 92, COL_HUD);
    draw_center_banner(cy + 12, "GAME OVER", 3, LCD_TFT_COLOR_RED, COL_HUD);

    char buf[32];
    snprintf(buf, sizeof(buf), "Score:%d  Best:%d", s_score, s_best);
    draw_center_banner(cy + 44, buf, 2, LCD_TFT_COLOR_YELLOW, COL_HUD);
    draw_center_banner(cy + 68, "Press to Retry", 2, LCD_TFT_COLOR_WHITE, COL_HUD);
}

void flappy_bird_update(bool flap_edge)
{
    if (s_state == GAME_READY) {
        if (flap_edge) {
            // Clear title text by resetting playfield and start flying
            reset_round();
            s_bird_vy = FLAP_VEL;
            s_state = GAME_PLAYING;
        }
        return;
    }

    if (s_state == GAME_OVER) {
        if (flap_edge) {
            reset_round();
            s_bird_vy = FLAP_VEL;
            s_state = GAME_PLAYING;
        }
        return;
    }

    // --- GAME_PLAYING ---
    if (flap_edge) {
        s_bird_vy = FLAP_VEL;
    }
    s_bird_vy += GRAVITY;
    if (s_bird_vy > MAX_FALL_VEL) {
        s_bird_vy = MAX_FALL_VEL;
    }
    s_bird_y += s_bird_vy;

    const int pt = play_top();
    const int pb = play_bottom();
    if (s_bird_y < (float)pt) {
        s_bird_y = (float)pt;
        s_bird_vy = 0.0f;
    }

    int cur_y = (int)s_bird_y;
    if (cur_y != s_prev_bird_y) {
        erase_bird(s_bird_x, s_prev_bird_y);
        s_prev_bird_y = cur_y;
    }

    bool hit = (cur_y + BIRD_H >= pb);

    for (int i = 0; i < NUM_PIPES; i++) {
        scroll_pipe(&s_pipes[i]);

        // Redraw full pipe if it just entered the screen
        if (s_pipes[i].x < lcd_tft_width() && s_pipes[i].x >= lcd_tft_width() - PIPE_SPEED) {
            draw_pipe_full(&s_pipes[i]);
        }

        // Score when bird passes pipe center
        if (!s_pipes[i].scored && (s_pipes[i].x + PIPE_W) < s_bird_x) {
            s_pipes[i].scored = true;
            s_score++;
            if (s_score > s_best) {
                s_best = s_score;
            }
            draw_hud();
        }

        // AABB collision check
        if (s_bird_x + BIRD_W - 2 > s_pipes[i].x && s_bird_x + 2 < s_pipes[i].x + PIPE_W) {
            if (cur_y + 1 < s_pipes[i].gap_y || cur_y + BIRD_H - 1 > s_pipes[i].gap_y + PIPE_GAP) {
                hit = true;
            }
        }
    }

    draw_bird(s_bird_x, cur_y);

    if (hit) {
        s_state = GAME_OVER;
        show_game_over();
    }
}
