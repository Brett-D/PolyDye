#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "board_pins.h"

#ifdef __cplusplus
extern "C" {
#endif

// Call first in app_main. Drives all cartridge lines LOW (output, with input enabled for read-back),
// turns the boost off and sets up the SD card-detect input. LEDs are left untouched until used.
void board_init_safe(void);

// IO1, enables both daughter-board boost rails. Off after board_init_safe().
void board_boost_set(bool on);
bool board_boost_get(void);
// esp_timer time (us) the boost last turned on, or -1 while it is off.
int64_t board_boost_on_since_us(void);
// The rails need this long after the boost turns on before the first live column (the stock firmware enables
// the boost long before it fires).
#define BOARD_BOOST_SETTLE_US 100000

typedef enum {
    BOARD_LED_OFF,
    BOARD_LED_ON,
    BOARD_LED_BLINK,
} board_led_mode_t;

// gpio must be BOARD_LED_A or BOARD_LED_B. The pin becomes an output on first use.
esp_err_t board_led_set(int gpio, board_led_mode_t mode);

// Raw level of the SD card-detect pin (polarity not verified yet).
int board_sd_cd_level(void);

#ifdef __cplusplus
}
#endif
