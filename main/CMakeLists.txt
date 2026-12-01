idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES lcd_tft weather_service world_map flappy_bird ui_weather esp_driver_gpio esp_wifi esp_netif esp_event nvs_flash)
