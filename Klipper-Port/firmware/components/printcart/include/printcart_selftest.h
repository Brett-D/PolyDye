// On-chip self-test of the cartridge bus. Reads the ESP32-S3's own output pads back, so no external
// test equipment is needed. Run it with the cartridge removed.
#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// 1. Bus map: at 10 kHz, drives each non-fire bus bit alone and reads all 12 pads (checks wiring, byte
//    order and that the bus idles LOW). F3/F5 are never held high.
// 2. Edge counts: sends full-speed columns and counts rising edges on every line with PCNT, comparing
//    against the generated buffer.
// With fire == true (player must be armed) step 2 includes F3/F5, and step 3 measures every F3/F5 pulse
// width with RMT against the configured pulse length. The fire variant is meant for a removed cartridge, so it
// does not need the boost; arming is the deliberate step. After any failure the remaining live transfers are
// skipped, and a fire self-test that failed disarms the player.
// Prints a report and returns ESP_OK only if every check passed.
esp_err_t printcart_selftest_run(bool fire);

#ifdef __cplusplus
}
#endif
