# font5x7.h comes from tr_board, which is written for the CoreS3: only its
# header is used, not the component.
idf_component_register(SRCS "main.c" "stick.c" "screen.c" "web.c"
                       PRIV_INCLUDE_DIRS "../../../../components/tr_board"
                       EMBED_TXTFILES "panel.html"
                       PRIV_REQUIRES tr_ota esp_driver_gpio esp_driver_i2c esp_driver_spi esp_driver_ledc
                                     esp_lcd esp_wifi esp_netif esp_timer esp_app_format esp_http_server app_update)
