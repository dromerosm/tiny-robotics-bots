idf_component_register(SRCS "main.c" "ap.c" "web.c" "ui.c"
                       PRIV_REQUIRES tr_ota tr_board esp_wifi esp_netif esp_event esp_timer nvs_flash
                                     esp_http_server)
