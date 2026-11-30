# The StickS3 board (ESP32-S3): power chip, buttons and IMU. bmi270_config.h
# comes from tr_board; only the header is used, not the component.
idf_component_register(SRCS "tr_stick.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "../tr_board"
                       REQUIRES esp_driver_i2c
                       PRIV_REQUIRES esp_driver_gpio)
