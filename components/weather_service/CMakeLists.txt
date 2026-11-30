idf_component_register(SRCS "weather_service.c"
                       INCLUDE_DIRS "include"
                       REQUIRES freertos
                       PRIV_REQUIRES esp_http_client mbedtls)
