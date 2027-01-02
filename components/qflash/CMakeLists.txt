idf_component_register(
    SRCS "qflash.c"
    INCLUDE_DIRS "include"
    REQUIRES
        lwip
        freertos
        esp_system
)
