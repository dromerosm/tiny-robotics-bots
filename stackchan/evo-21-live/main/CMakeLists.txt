idf_component_register(SRCS "main.c" "audio.c" "codec.c" "voice.c" "video.c" "cam.c" "h264cam.c"
                            "live.c" "webrtc.c" "srtp.c" "sctp.c" "sdp.c" "stun.c" "ui.c" "gfx.c" "crash.c" "json_text.c" "crypto_check.c"
                       PRIV_REQUIRES tr_ota tr_board esp_http_server esp_http_client esp_wifi esp_netif
                                     esp_timer mbedtls vfs esp_system esp_app_format esp_driver_i2c
                                     esp_driver_i2s esp_driver_cam esp_psram heap lwip nvs_flash espressif__esp_audio_codec)
# The sample loops, the talk and the camera built for speed; the C here is
# small, so -O2 costs little flash. minih264 (h264cam.c) relies on NULL plus
# offset tricks: keep GCC from deleting those checks.
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -fno-delete-null-pointer-checks)
# minih264 has helpers it does not use.
set_source_files_properties(h264cam.c PROPERTIES COMPILE_OPTIONS -Wno-unused-function)
# Every panic goes through crash.c first, which keeps it for GET /video.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
