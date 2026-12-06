# font5x7.h comes from tr_board, which is written for the CoreS3: only its
# header is used, not the component.
idf_component_register(SRCS "main.c" "lab.c" "labtab.c" "screen.c"
                       PRIV_INCLUDE_DIRS "../../../components/tr_board"
                       PRIV_REQUIRES tr_ota tr_stick esp_driver_spi esp_driver_ledc esp_lcd
                                     esp_wifi esp_netif esp_timer esp_event esp_http_client
                                     esp_http_server)
