idf_component_register(SRCS "main.c" "gfx.c" "ui.c" "settings.c" "sound.c" "status.c"
                            "photos.c" "power.c" "app_status.c" "app_wifi.c" "app_photo.c"
                       PRIV_INCLUDE_DIRS "../../../../components/tr_board"
                       PRIV_REQUIRES tr_ota tr_board esp_http_server esp_wifi esp_netif esp_timer
                                     esp_pm esp_partition spi_flash nvs_flash)
