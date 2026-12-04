idf_component_register(SRCS "main.c" "csi.c"
                       PRIV_REQUIRES tr_ota esp_wifi esp_netif esp_http_server esp_timer lwip)
