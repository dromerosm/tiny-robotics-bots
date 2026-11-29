idf_component_register(SRCS "main.c" "test.c" "parts.c" "bmm150/bmm150.c"
                       PRIV_REQUIRES tr_ota tr_board tr_web)
