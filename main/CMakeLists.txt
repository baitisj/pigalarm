idf_component_register(
    SRCS
        main.c
        app_config.c
        batt_alarm.c
        bench_console.c
        bme280_sensor.c
        alert_manager.c
        wifi_manager.c
        net_time.c
        ntfy_client.c
        ntfy_msg.c
        ble_bms.c
        ble_nus_client.c
        lv_mem_psram.c
        bms_disc.c
        mirror_codec.c
        screen_mirror.c
        bms_eco.c
        bms_jbd.c
        trend_log.c
        ui_battery.c
        ui_discover.c
        ui_icons.c
        ui_kbd.c
        ui_main.c
        ui_mirror.c
        ui_network.c
        ui_ntfy.c
        ui_time.c
        ui_time_axis.c
    INCLUDE_DIRS "."
    EMBED_TXTFILES
        mirror_page.html
    REQUIRES
        nvs_flash
        esp_driver_uart
        esp_driver_i2c
        esp_timer
        esp_wifi
        esp_netif
        esp_event
        lwip
        esp_http_client
        esp_http_server
        mbedtls
        bt
)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error=cpp)

# LVGL's allocator (CONFIG_LV_USE_CUSTOM_MALLOC) lives in lv_mem_psram.c:
# make the linker keep it even though only the lvgl library calls it.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u lv_malloc_core")

idf_build_get_property(build_components BUILD_COMPONENTS)
if("lvgl__lvgl" IN_LIST build_components)
    idf_component_get_property(LVGL_LIB lvgl__lvgl COMPONENT_LIB)
    if(TARGET ${LVGL_LIB})
        target_compile_options(${LVGL_LIB} PRIVATE -Wno-error=attributes -Wno-error=cpp)
    endif()
endif()
