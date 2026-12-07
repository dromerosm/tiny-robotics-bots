idf_component_register(SRCS "main.c" "ap.c" "web.c" "ui.c" "lab.c" "firewall.c" "tls.c" "events.c"
                       PRIV_REQUIRES bootloader_support esp_app_format tr_ota tr_board esp_wifi esp_netif esp_event esp_timer nvs_flash
                                     esp_http_server lwip esp_https_server esp-tls mbedtls)

# The firewall's hooks run inside lwIP (firewall.c): lwIP includes lab_hooks.h.
idf_component_get_property(lwip lwip COMPONENT_LIB)
target_compile_options(${lwip} PRIVATE "-I${CMAKE_CURRENT_LIST_DIR}")
target_compile_definitions(${lwip} PRIVATE "-DESP_IDF_LWIP_HOOK_FILENAME=\"lab_hooks.h\"")
# lwIP calls the hooks, so they must stay in the link.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u lab_ip4_input" "-u lwip_hook_ip6_input")
