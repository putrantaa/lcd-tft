idf_component_register(SRCS "ui_weather.c"
                       INCLUDE_DIRS "include"
                       REQUIRES lcd_tft weather_service world_map)
