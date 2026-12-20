idf_component_register(SRCS "main.c" "audio.c" "video.c" "live.c" "ui.c" "gfx.c" "crash.c" "json_text.c"
                       PRIV_REQUIRES tr_ota tr_board esp_http_server esp_http_client esp_wifi esp_netif
                                     esp_timer mbedtls vfs esp_system esp_app_format esp_ringbuf)
# The sample loops, the talk and the camera built for speed; the C here is
# small, so -O2 costs little flash.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
# Every panic goes through crash.c first, which keeps it for GET /video.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
