#include "board.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "board";

static const gpio_num_t s_cart_pins[BOARD_CART_BUS_BITS] = BOARD_CART_PINS_INIT;
static bool s_boost_on;
static int64_t s_boost_on_at;  // esp_timer time the boost last turned on

typedef struct {
    int gpio;
    bool configured;
    bool blinking;
    bool level;
    esp_timer_handle_t blink_timer;
} led_state_t;

static led_state_t s_leds[] = {
    {.gpio = BOARD_LED_A},
    {.gpio = BOARD_LED_B},
};

// Serialises the blink callback with mode changes: esp_timer_stop() does not wait for a callback
// that is already running.
static portMUX_TYPE s_led_lock = portMUX_INITIALIZER_UNLOCKED;

void board_init_safe(void)
{
    uint64_t mask = 0;
    for (int i = 0; i < BOARD_CART_BUS_BITS; i++) {
        gpio_set_level(s_cart_pins[i], 0);
        mask |= 1ULL << s_cart_pins[i];
    }
    const gpio_config_t cart = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cart));
    // Drive strength as the stock PolyDye firmware sets it: level 1 on the logic lines into the CD4504s, level 3 on
    // F3/F5, which drive the pulse limiters' MOSFET gates (default is level 2 everywhere).
    for (int i = 0; i < BOARD_CART_BUS_BITS; i++) {
        const bool fire = s_cart_pins[i] == BOARD_CART_F3 || s_cart_pins[i] == BOARD_CART_F5;
        ESP_ERROR_CHECK(gpio_set_drive_capability(s_cart_pins[i], fire ? GPIO_DRIVE_CAP_3 : GPIO_DRIVE_CAP_1));
    }

    gpio_set_level(BOARD_BOOST_EN, 0);
    const gpio_config_t boost = {
        .pin_bit_mask = 1ULL << BOARD_BOOST_EN,
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&boost));
    s_boost_on = false;

    const gpio_config_t cd = {
        .pin_bit_mask = 1ULL << BOARD_SD_CD,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cd));

    ESP_LOGI(TAG, "cartridge lines LOW, boost off");
}

void board_boost_set(bool on)
{
    if (on && !s_boost_on) {
        s_boost_on_at = esp_timer_get_time();
    }
    gpio_set_level(BOARD_BOOST_EN, on ? 1 : 0);
    s_boost_on = on;
    ESP_LOGW(TAG, "boost enable (IO%d) %s", BOARD_BOOST_EN, on ? "ON" : "off");
}

int64_t board_boost_on_since_us(void)
{
    return s_boost_on ? s_boost_on_at : -1;
}

bool board_boost_get(void)
{
    return s_boost_on;
}

static void led_blink_cb(void *arg)
{
    led_state_t *led = arg;
    taskENTER_CRITICAL(&s_led_lock);
    if (led->blinking) {
        led->level = !led->level;
        gpio_set_level(led->gpio, led->level);
    }
    taskEXIT_CRITICAL(&s_led_lock);
}

esp_err_t board_led_set(int gpio, board_led_mode_t mode)
{
    led_state_t *led = NULL;
    for (size_t i = 0; i < sizeof(s_leds) / sizeof(s_leds[0]); i++) {
        if (s_leds[i].gpio == gpio) {
            led = &s_leds[i];
        }
    }
    if (!led) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!led->configured) {
        gpio_set_level(gpio, 0);
        const gpio_config_t cfg = {
            .pin_bit_mask = 1ULL << gpio,
            .mode = GPIO_MODE_INPUT_OUTPUT,
            .intr_type = GPIO_INTR_DISABLE,
        };
        ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "led gpio");
        const esp_timer_create_args_t targs = {
            .callback = led_blink_cb,
            .arg = led,
            .name = "led",
        };
        ESP_RETURN_ON_ERROR(esp_timer_create(&targs, &led->blink_timer), TAG, "led timer");
        led->configured = true;
    }
    esp_timer_stop(led->blink_timer);
    taskENTER_CRITICAL(&s_led_lock);
    led->blinking = (mode == BOARD_LED_BLINK);
    if (!led->blinking) {
        led->level = (mode == BOARD_LED_ON);
        gpio_set_level(gpio, led->level);
    }
    taskEXIT_CRITICAL(&s_led_lock);
    if (mode == BOARD_LED_BLINK) {
        return esp_timer_start_periodic(led->blink_timer, 250 * 1000);
    }
    return ESP_OK;
}

int board_sd_cd_level(void)
{
    return gpio_get_level(BOARD_SD_CD);
}
