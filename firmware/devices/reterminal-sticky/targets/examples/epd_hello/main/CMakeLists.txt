idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES bsp esp_psram esp_driver_gpio esp_driver_spi esp_driver_i2c esp_timer spi_flash
)
