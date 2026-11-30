idf_component_register(SRCS "flappy_bird.c"
                       INCLUDE_DIRS "include"
                       REQUIRES lcd_tft
                       PRIV_REQUIRES esp_hw_support)
