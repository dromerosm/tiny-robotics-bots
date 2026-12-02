# BALA2 Fire only (ESP32). For other chips (StackChan's ESP32-S3) the
# component is empty, so the examples there still build.
if(NOT IDF_TARGET STREQUAL "esp32")
    idf_component_register()
    return()
endif()

# tr_ota gives the pieces both robots share: the Host guard, the token check,
# the key maker, the update writer and the page icon (tr_ota_parts.h). Only
# those files are linked in; tr_ota's own Wi-Fi and server stay out.
idf_component_register(SRCS "bala2_link.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_http_server
                                     app_update esp_app_format esp_timer esp_eth tr_ota)
