idf_component_register(SRCS "printcart_genwaveform.c" "printcart_templates.c" "printcart_template.c"
                            "printcart_check.c" "printcart_patterns.c" "printcart_clock.c" "printcart_bus.c"
                            "printcart_player.c" "printcart_selftest.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "."
                       REQUIRES esp_common
                       PRIV_REQUIRES board esp_driver_gpio pdclock esp_driver_pcnt esp_driver_rmt
                                     esp_hw_support esp_timer hal soc esp_rom freertos log)

# Every column is rendered and safety-checked before it is sent, and that has to keep up with the bus at the shortest
# column period (one word every 350 ns at the stock clock; 300 ns at the faster clock this was measured on). At the project's -Og the two took about twice as long as the bus
# needed to send the column, so a run at a short period ran out of prepared columns. The spit patterns are generated
# per column too.
set_source_files_properties(printcart_genwaveform.c printcart_check.c printcart_patterns.c
                            PROPERTIES COMPILE_OPTIONS "-O2")
