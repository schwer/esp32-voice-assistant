idf_component_register(
    SRCS "appointments.c" "calendar_logic.c" "ics_parse.c" "calendar_sync.c" "cal_link.c"
    INCLUDE_DIRS "include"
    REQUIRES json
    PRIV_REQUIRES storage settings esp_http_client esp-tls
)
