# The message a remote control sends to a robot over ESP-NOW, the pairing and
# the replay check (replay.c is plain C, tested in tests/host).
idf_component_register(SRCS "tr_remote.c" "replay.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_wifi nvs_flash)
