idf_component_register(SRCS "lcd_tft.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_lcd
                       PRIV_REQUIRES esp_driver_spi esp_driver_gpio)
