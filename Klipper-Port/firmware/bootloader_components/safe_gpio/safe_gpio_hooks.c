// Second-stage bootloader hook: drive every cartridge line LOW as early as possible,
// so F3/F5 (nozzle fire) cannot float high while the app is loading.
// Runs before BSS, flash and logging are set up: register writes only.
#include <stdint.h>
#include <stdbool.h>
#include "soc/gpio_struct.h"
#include "soc/gpio_sig_map.h"
#include "hal/gpio_ll.h"
#include "esp_rom_gpio.h"
#include "board_pins.h"

static const uint8_t s_cart_pins[BOARD_CART_BUS_BITS] = BOARD_CART_PINS_INIT;

// Referenced by the bootloader's link flags so this component is pulled in.
void bootloader_hooks_include(void)
{
}

void bootloader_before_init(void)
{
    for (int i = 0; i < BOARD_CART_BUS_BITS; i++) {
        uint32_t pin = s_cart_pins[i];
        gpio_ll_set_level(&GPIO, pin, 0);
        esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
        esp_rom_gpio_pad_select_gpio(pin);
        gpio_ll_output_enable(&GPIO, pin);
    }
}
