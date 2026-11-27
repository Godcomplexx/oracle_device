idf_component_register(
    SRCS "main.c" "uc8253.c"
    PRIV_REQUIRES esp_driver_gpio esp_driver_spi esp_timer
    EMBED_FILES "card_intro.bin" "threshold.bin" "threshold_text.bin"
)
