idf_component_register(SRCS "main.c" PRIV_REQUIRES esp_driver_i2c esp_timer)
if(DEFINED GLITCH)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE GLITCH=${GLITCH})
endif()
