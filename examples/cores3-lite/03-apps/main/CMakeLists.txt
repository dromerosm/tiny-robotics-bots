idf_component_register(SRCS "main.c" "gfx.c" "ui.c" "settings.c" "sound.c" "status.c"
                            "photos.c" "power.c" "talk.c" "app_talk.c" "sensors.c" "app_status.c" "app_wifi.c" "app_photo.c"
                       PRIV_INCLUDE_DIRS "../../../../components/tr_board"
                       PRIV_REQUIRES tr_ota tr_board esp_http_server esp_wifi esp_netif esp_timer
                                     esp_pm esp_partition spi_flash nvs_flash esp_http_client mbedtls tr_bmm150)
# The talk (from StackChan's 12-talk) built for speed, as 12-talk is; the
# rest of the app for size.
set_source_files_properties(talk.c PROPERTIES COMPILE_OPTIONS "-O2")
