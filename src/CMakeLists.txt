idf_component_register(
    SRCS "main.c" "mesh_protocol.c" "mesh_manager.c" "mesh_web.c" "mesh_dns.c" "mesh_storage.c" "mesh_storage_format.c" "mesh_sdtest_core.c" "mesh_memory.c" "web_assets.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_gpio esp_driver_spi esp_driver_rmt esp_driver_sdspi esp_wifi esp_event esp_netif nvs_flash esp_http_server lwip fatfs sdmmc esp_partition bootloader_support spi_flash esp_psram heap
)
