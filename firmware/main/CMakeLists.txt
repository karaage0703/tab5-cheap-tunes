idf_component_register(SRCS "capture.c" "board_audio.c"
    PRIV_REQUIRES esp_driver_usb_serial_jtag esp_driver_i2c esp_driver_i2s esp_psram)
