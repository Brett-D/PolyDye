// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "cart_level.h"

#include <stdio.h>
#include <string.h>
#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "printcart_player.h"

static const int s_pins[BOARD_CART_BUS_BITS] = BOARD_CART_PINS_INIT;
static const char *const s_names[CART_LEVEL_LINES] = {"d1", "d2", "d3", "csync", "s2",
                                                      "s4", "s1", "s5", "dclk",  "s3"};
_Static_assert(CART_LEVEL_LINES == 10 && BOARD_CART_BUS_BITS == 12, "bits 10 and 11 are F3/F5");

// Serialises set/off between the console, the Klipper task and the timeout callback.
static SemaphoreHandle_t s_mutex;
static StaticSemaphore_t s_mutex_buf;
static esp_timer_handle_t s_toggle;
static esp_timer_handle_t s_timeout;

static int s_bit = -1;
static cart_level_mode_t s_mode;
static bool s_high;
static int64_t s_deadline;
// esp_timer_stop() doesn't wait for a callback that is already running, so the toggle callback and teardown
// share this lock, and every GPIO write happens under it.
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static void off_locked(void)
{
    esp_timer_stop(s_toggle);
    esp_timer_stop(s_timeout);
    portENTER_CRITICAL(&s_lock);
    if (s_bit >= 0) {
        gpio_set_level(s_pins[s_bit], 0);
        s_bit = -1;
    }
    portEXIT_CRITICAL(&s_lock);
}

static void toggle_cb(void *arg)
{
    portENTER_CRITICAL(&s_lock);
    if (s_bit >= 0) {
        s_high = !s_high;
        gpio_set_level(s_pins[s_bit], s_high);
    }
    portEXIT_CRITICAL(&s_lock);
}

static void timeout_cb(void *arg)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    // A late callback from an earlier hold must not end the current one: only act once its deadline passed.
    if (s_bit >= 0 && esp_timer_get_time() >= s_deadline) {
        printf("\ncart level: 5 minutes up, %s back to LOW\n", s_names[s_bit]);
        off_locked();
    }
    xSemaphoreGive(s_mutex);
}

void cart_level_init(void)
{
    s_mutex = xSemaphoreCreateMutexStatic(&s_mutex_buf);
    const esp_timer_create_args_t t1 = {.callback = toggle_cb, .name = "lvl_toggle"};
    const esp_timer_create_args_t t2 = {.callback = timeout_cb, .name = "lvl_timeout"};
    ESP_ERROR_CHECK(esp_timer_create(&t1, &s_toggle));
    ESP_ERROR_CHECK(esp_timer_create(&t2, &s_timeout));
}

esp_err_t cart_level_set(int bus_bit, cart_level_mode_t mode)
{
    if (bus_bit < 0 || bus_bit >= CART_LEVEL_LINES || mode > CART_LEVEL_SLOW) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    printcart_player_status_t st;
    printcart_player_get_status(&st);
    if (st.running) {
        xSemaphoreGive(s_mutex);
        return ESP_ERR_INVALID_STATE;  // the bus owns the pins during a run
    }
    off_locked();
    portENTER_CRITICAL(&s_lock);
    s_bit = bus_bit;
    s_mode = mode;
    s_high = mode != CART_LEVEL_LOW;
    s_deadline = esp_timer_get_time() + (int64_t)CART_LEVEL_TIMEOUT_S * 1000 * 1000;
    gpio_set_level(s_pins[bus_bit], s_high);
    portEXIT_CRITICAL(&s_lock);
    if (mode == CART_LEVEL_SLOW) {
        esp_timer_start_periodic(s_toggle, 1000 * 1000);
    }
    esp_timer_start_once(s_timeout, (uint64_t)CART_LEVEL_TIMEOUT_S * 1000 * 1000);
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

void cart_level_off(void)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    off_locked();
    xSemaphoreGive(s_mutex);
}

void cart_level_get(cart_level_state_t *st)
{
    portENTER_CRITICAL(&s_lock);
    st->bus_bit = s_bit;
    st->mode = s_mode;
    st->high = s_bit >= 0 && s_high;
    int64_t left = s_bit >= 0 ? s_deadline - esp_timer_get_time() : 0;
    portEXIT_CRITICAL(&s_lock);
    st->remaining_s = left > 0 ? (uint32_t)((left + 999999) / 1000000) : 0;
}

int cart_level_bit_by_name(const char *name)
{
    for (int i = 0; i < CART_LEVEL_LINES; i++) {
        if (strcmp(name, s_names[i]) == 0) {
            return i;
        }
    }
    return -1;
}

const char *cart_level_name(int bus_bit)
{
    return bus_bit >= 0 && bus_bit < CART_LEVEL_LINES ? s_names[bus_bit] : "?";
}

int cart_level_gpio(int bus_bit)
{
    return bus_bit >= 0 && bus_bit < CART_LEVEL_LINES ? s_pins[bus_bit] : -1;
}
