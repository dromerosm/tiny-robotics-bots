idf_component_register(SRCS "main.c" "gfx.c" "ui.c" "settings.c" "sound.c" "status.c" "skin.c"
                            "voices.c" "look.c" "photos.c" "power.c" "talk.c" "app_talk.c" "sensors.c"
                            "app_settings.c" "app_photo.c"
                       PRIV_INCLUDE_DIRS "../../../components/tr_board"
                       PRIV_REQUIRES tr_ota tr_board esp_http_server esp_wifi esp_netif esp_timer
                                     esp_pm esp_partition spi_flash nvs_flash esp_http_client mbedtls
                       # The built-in avatar (skin/knight.py, then skin/make_skin.py).
                       EMBED_FILES "skin_helmet.bin")
# The talk (from StackChan's 12-talk) built for speed, as 12-talk is; the
# rest of the app for size.
set_source_files_properties(talk.c PROPERTIES COMPILE_OPTIONS "-O2")
