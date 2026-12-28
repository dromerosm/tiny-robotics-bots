idf_component_register(SRCS "main.c" "gfx.c" "ui.c" "ui_draw.c" "settings.c" "sound.c" "status.c" "power.c"
                            "sensors.c" "timers.c" "app_rest.c" "app_timers.c" "app_alarm.c"
                            "app_status.c" "app_weather.c" "app_transit.c" "app_home.c" "app_photos.c"
                            "icons.c" "net.c" "h2.c" "h2core.c" "kdata.c" "pcache.c" "fx.c" "demo.c" "door.c" "door_nn.c" "fridge.c" "record.c" "app_record.c"
                       PRIV_INCLUDE_DIRS "../../../components/tr_board"
                       PRIV_REQUIRES tr_ota tr_board esp_http_server esp_wifi esp_netif esp_timer
                                     esp_pm nvs_flash esp_driver_gpio esp_http_client esp-tls mbedtls heap)
