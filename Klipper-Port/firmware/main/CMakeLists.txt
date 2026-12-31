idf_component_register(SRCS "main.c" "console_cmds.c" "cart_cmds.c" "cart_level.c" "link_cmds.c" "sdcard.c" "config_file.c" "wifi.c"
                            "klipper_link.c" "data_port.c" "fw_update.c" "boot_info.c"
                       PRIV_REQUIRES board appconfig printcart console esp_driver_gpio esp_driver_sdmmc sdmmc fatfs
                                     esp_wifi esp_netif esp_event esp_timer esp_app_format nvs_flash lwip
                                     klipperlink pdclock passstore usbdev heap app_update mbedtls)
