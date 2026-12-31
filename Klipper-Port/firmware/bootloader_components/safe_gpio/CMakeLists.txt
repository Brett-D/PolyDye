idf_component_register(SRCS "safe_gpio_hooks.c"
                       PRIV_INCLUDE_DIRS "../../components/board/include"
                       PRIV_REQUIRES hal soc esp_rom)
