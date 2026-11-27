idf_component_register(
    SRCS "main.c" "mesh_radio.c" "mesh_radio_sx1278.c" "mesh_node.c" "mesh_relay.c" "mesh_filter.c" "mesh_ratelimit.c" "mesh_auth.c" "mesh_protocol.c" "mesh_crypto.c" "mesh_crypto_psa.c" "mesh_manager.c" "mesh_web.c" "mesh_dns.c" "mesh_storage.c" "mesh_storage_format.c" "mesh_archive.c" "mesh_sdtest_core.c" "mesh_memory.c" "web_assets.c" "mesh_airtime.c" "mesh_neighbour.c" "mesh_identity.c" "mesh_outbox.c" "mesh_hold.c" "mesh_mailbox.c" "mesh_route.c"
    INCLUDE_DIRS "."
    REQUIRES mbedtls esp_driver_gpio esp_driver_spi esp_driver_rmt esp_driver_sdspi esp_wifi esp_event esp_netif nvs_flash esp_http_server lwip fatfs sdmmc esp_partition bootloader_support spi_flash esp_psram heap
)
