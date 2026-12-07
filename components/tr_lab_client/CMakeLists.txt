# font5x7.h comes from tr_board, which is written for the CoreS3: only its
# header is used, not the component.
#
# TLS tests: the lab's certificates come from a folder given at build time,
# LAB_TLS_DIR (relative to the repo, for example .tools/lab-tls, which git
# ignores), never from git: ca.pem, wrong-ca.pem, client.pem, client.key.
# Without them the app builds without the TLS test.
set(tls_files "")
set(tls_dir "$ENV{LAB_TLS_DIR}")
if(tls_dir)
    if(NOT IS_ABSOLUTE "${tls_dir}")
        set(tls_dir "${CMAKE_CURRENT_LIST_DIR}/../../${tls_dir}")
    endif()
    foreach(f ca.pem wrong-ca.pem client.pem client.key)
        if(NOT EXISTS "${tls_dir}/${f}")
            message(FATAL_ERROR "LAB_TLS_DIR has no ${f}")
        endif()
        list(APPEND tls_files "${tls_dir}/${f}")
    endforeach()
endif()

set(probe_src "")
if(CONFIG_TR_LAB_PROBE)
    set(probe_src "probe.c")
endif()
idf_component_register(SRCS ${probe_src} "lab.c" "labtab.c" "screen.c"
                       INCLUDE_DIRS "."
                       PRIV_INCLUDE_DIRS "../tr_board"
                       PRIV_REQUIRES tr_ota tr_stick esp_driver_spi esp_driver_ledc esp_lcd
                                     esp_wifi esp_netif esp_timer esp_event esp_http_client
                                     esp_http_server esp-tls nvs_flash
                       EMBED_TXTFILES ${tls_files})
if(tls_files)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE LAB_TLS=1)
endif()
