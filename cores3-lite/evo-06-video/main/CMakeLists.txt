idf_component_register(SRCS "main.c" "audio.c" "video.c" "live.c" "ui.c"
                       PRIV_REQUIRES tr_ota tr_board esp_http_server esp_http_client esp_wifi
                                     esp_timer mbedtls vfs)
# The sample loops, the talk and the camera built for speed; the C here is
# small, so -O2 costs little flash.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
