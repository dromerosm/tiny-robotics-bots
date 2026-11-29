idf_component_register(SRCS "main.c" "test.c" "parts.c" "web.c"
                       PRIV_REQUIRES tr_ota tr_board esp_http_server esp_wifi esp_netif esp_timer
                                     app_update esp_app_format
                       EMBED_TXTFILES "panel.html")
