idf_component_register(
    SRCS
        "app_main.c"
        "config_manager.c"
        "transport_usb.c"
        "health_monitor.c"
    INCLUDE_DIRS "."
    REQUIRES
        nvs_flash
        json
        esp_hw_support
        esp_common
        esp_system
        esp_timer
        esp_app_format
        freertos
)
