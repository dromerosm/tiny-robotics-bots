idf_component_register(SRCS "main.c" "track.c" "events.c" "light.c" "aim.c" "watch.c" "face.cpp"
                            "audio.c" "codec.c" "voice.c" "video.c" "cam.c" "h264cam.c"
                            "live.c" "webrtc.c" "srtp.c" "sctp.c" "sdp.c" "stun.c" "crash.c" "json_text.c" "crypto_check.c"
                       PRIV_REQUIRES tr_ota tr_board tr_web esp_http_server esp_http_client esp_wifi esp_netif
                                     esp_timer mbedtls vfs esp_system esp_app_format esp_driver_i2c
                                     esp_driver_i2s esp_driver_cam esp_psram heap lwip nvs_flash espressif__esp_audio_codec)
# minih264 (h264cam.c) relies on NULL plus offset tricks: keep GCC from
# deleting those checks.
target_compile_options(${COMPONENT_LIB} PRIVATE -fno-delete-null-pointer-checks)
# minih264 has helpers it does not use.
set_source_files_properties(h264cam.c PROPERTIES COMPILE_OPTIONS -Wno-unused-function)
# Every panic goes through crash.c first, which keeps it for GET /video.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")

# esp-dl builds only the operations the face model needs (see face-req.yml).
idf_build_get_property(build_components BUILD_COMPONENTS)
if("espressif__esp-dl" IN_LIST build_components)
    idf_component_get_property(espdl_dir espressif__esp-dl COMPONENT_DIR)
    include(${espdl_dir}/cmake/compile_register.cmake)
    esp_dl_compile_add_yml(${COMPONENT_DIR}/face-req.yml)
endif()
