idf_component_register(SRCS "tr_ota.c" "tr_ota_parts.c" "tr_guard.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_http_server
                       PRIV_REQUIRES esp_wifi esp_netif esp_event nvs_flash
                                     app_update esp_app_format esp_timer esp_system
                       EMBED_TXTFILES "favicon.svg"
                       EMBED_FILES "apple-touch-icon.png")
