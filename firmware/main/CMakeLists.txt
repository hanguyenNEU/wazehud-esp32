# Phần phụ thuộc board chọn theo CONFIG_HUD_BOARD_* (xem docs/PORTING.md).
if(CONFIG_HUD_BOARD_CYD_2432S028)
    set(board_srcs "ui/board_cyd_2432s028.c" "ui/touch_xpt2046.c" "ui/ui_side_buttons.c")
    set(board_def BOARD_CYD_2432S028)
else()
    set(board_srcs "ui/board_es3c28p.c" "ui/touch_ft6336.c")
    set(board_def BOARD_ES3C28P)
endif()

idf_component_register(
    SRCS "main.c"
         "system/hud_clock.c"
         "system/screen_power.c"
         "system/gesture_router.c"
         "system/lunar_calendar.c"
         ${board_srcs}
         "ui/touch_core.c"
         "ui/ui_navigator.c"
         "ui/ui_router.c"
         "ui/ui_system.c"
         "ui/ui_clock.c"
         "ui/ui_menu.c"
         "ui/ui_wifi.c"
         "ui/ui_settings.c"
         "ui/ui_trip.c"
         "ui/ui_saver.c"
         "ui/ui_input.c"
         "ui/anim_bg.c"
         "ui/ui_maneuver.c"
         "ui/assets/bg_forest_city.c"
         "ui/assets/font_circle_100.c"
         "ui/assets/font_circle_54.c"
         "ui/assets/font_circle_62.c"
         "ui/assets/font_circle_70.c"
         "ui/assets/font_circle_78.c"
         "ui/assets/font_circle_82.c"
         "ui/assets/font_dist_30.c"
         "ui/assets/font_dist_34.c"
         "ui/assets/font_dist_40.c"
         "ui/assets/font_icon_26.c"
         "ui/assets/font_icon_44.c"
         "ui/assets/font_icon_64.c"
         "ui/assets/font_limit_40.c"
         "ui/assets/font_speed_112.c"
         "ui/assets/font_vn_16.c"
         "ui/assets/font_vn_20.c"
         "ui/assets/font_vn_22.c"
         "ui/assets/font_vn_26.c"
         "ui/assets/hud_alert_bitmaps.c"
         "ui/assets/logo_splash.c"
         "ble/hlp_ble.c"
         "app/hud_decode.c"
         "app/hud_alerts.c"
         "app/gps_link.c"
         "app/bg_store.c"
         "app/trip_link.c"
         "app/msg_asm.c"
         # Bản cấu hình thiết bị của SẢN PHẨM. hlp/hlp_device_config.c là bản
         # mẫu của SDK, giữ lại để đối chiếu nhưng không nằm trong build.
         "app/hud_config.c"
          "net/ota.c"
          "net/ota_online.c"
          "net/wifi_manager.c"
          "net/wifi_ap_config.c"
          "net/ntp_sync.c"
         "hlp/hlp_core.c"
         "hlp/hlp_messages.c"
    INCLUDE_DIRS "." "system" "hlp" "ble" "ui" "app" "net"
    REQUIRES bt driver nvs_flash cjson esp_lcd esp_driver_gpio esp_driver_ledc esp_timer
             esp_driver_spi esp_driver_i2c esp_wifi esp_http_server esp_http_client esp-tls
             app_update esp_https_ota esp_app_format mbedtls esp_netif esp_event esp_psram esp_partition esp_rom
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE ${board_def})
