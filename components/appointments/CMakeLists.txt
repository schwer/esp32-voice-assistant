idf_component_register(
    SRCS "appointments.c" "calendar_logic.c"
    INCLUDE_DIRS "include"
    REQUIRES json
    PRIV_REQUIRES storage
)
