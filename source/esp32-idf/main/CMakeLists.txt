idf_component_register(
    SRCS
        "main.cpp"
        "settings.cpp"
        "clock_display.cpp"
        "wifi_mgr.cpp"
        "time_sync.cpp"
        "web_server.cpp"
    INCLUDE_DIRS "."
    REQUIRES
        nvs_flash
        esp_wifi
        esp_netif
        esp_event
        esp_http_server
        esp_https_server
        esp_adc
        esp_timer
        app_update
        cjson
        mbedtls
        led_strip
        littlefs
    EMBED_TXTFILES
        "certs/default_cert.pem"
        "certs/default_key.pem"
)

littlefs_create_partition_image(storage ../storage FLASH_IN_PROJECT)
