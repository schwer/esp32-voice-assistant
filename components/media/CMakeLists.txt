idf_component_register(
    SRCS "media.c" "media_logic.c"
    INCLUDE_DIRS "include"
    REQUIRES json
    PRIV_REQUIRES esp_http_client esp-tls audio dsp esp_audio_codec
)
