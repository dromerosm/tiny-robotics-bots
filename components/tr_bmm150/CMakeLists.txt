idf_component_register(SRCS "tr_bmm150.c" "bmm150/bmm150.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "bmm150"
                       REQUIRES esp_driver_i2c)
