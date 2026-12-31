// PolyDye main board pin map (ESP32-S3-WROOM-1-N8R8).
// Sources and confidence levels: hardware/README.md. This header is shared with the bootloader hook,
// so keep it free of ESP-IDF includes.
#pragma once

// Cartridge bus, listed in LCD_CAM i80 bus-bit order (bit 0 first). Verified by continuity 2026-11-15.
#define BOARD_CART_D1     10  // bit 0, 9 V side
#define BOARD_CART_D2     18  // bit 1, 9 V side
#define BOARD_CART_D3      8  // bit 2, 9 V side
#define BOARD_CART_CSYNC   9  // bit 3, 9 V side
#define BOARD_CART_S2     11  // bit 4, 16 V side
#define BOARD_CART_S4     47  // bit 5, 16 V side
#define BOARD_CART_S1     21  // bit 6, 16 V side
#define BOARD_CART_S5     14  // bit 7, 16 V side
#define BOARD_CART_DCLK   13  // bit 8, 16 V side
#define BOARD_CART_S3     12  // bit 9, 16 V side
#define BOARD_CART_F3     48  // bit 10, PWRA nozzle fire via pulse limiter. Must stay LOW unless pulsed.
#define BOARD_CART_F5     17  // bit 11, PWRB nozzle fire via pulse limiter. Must stay LOW unless pulsed.

#define BOARD_CART_BUS_BITS 12
#define BOARD_CART_PINS_INIT {                                                      \
    BOARD_CART_D1, BOARD_CART_D2, BOARD_CART_D3, BOARD_CART_CSYNC,                  \
    BOARD_CART_S2, BOARD_CART_S4, BOARD_CART_S1, BOARD_CART_S5,                     \
    BOARD_CART_DCLK, BOARD_CART_S3, BOARD_CART_F3, BOARD_CART_F5 }

// SD card, 4-bit SDMMC.
#define BOARD_SD_CLK  15
#define BOARD_SD_CMD  16
#define BOARD_SD_D0    6
#define BOARD_SD_D1    7
#define BOARD_SD_D2    4
#define BOARD_SD_D3    5
#define BOARD_SD_CD   39  // input with pull-up; active-low: 0 = card present (verified A9)

// The "9 V" / "16 V" side names above are the reference design's; PolyDye's rails measure about 7.6 V and 12.6 V.
#define BOARD_BOOST_EN  1  // HIGH enables both daughter-board rails (J6.1 12.6 V, J6.2 7.6 V); verified B4
#define BOARD_LED_A    38  // D6, active-high; verified A8
#define BOARD_LED_B    40  // D8, active-high; verified A8
