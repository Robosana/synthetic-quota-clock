idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    EMBED_FILES
        "partition_table.bin"
        "ota_data.bin"
    REQUIRES
        nvs_flash
        esp_wifi
        esp_netif
        esp_event
        esp_http_server
        app_update
        bootloader_support
        esp_partition
        esp_hw_support
        spi_flash
        lwip
        qflash
)
