# The message a remote control sends to a robot over ESP-NOW, and the pairing.
idf_component_register(SRCS "tr_remote.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_wifi)
