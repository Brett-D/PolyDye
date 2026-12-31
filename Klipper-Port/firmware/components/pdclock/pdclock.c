// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "pdclock.h"

#include "driver/gptimer.h"
#include "esp_attr.h"
#include "esp_check.h"

static const char *TAG = "pdclock";

static gptimer_handle_t s_timer;
static pdclock_alarm_cb_t s_cb;
static void *s_cb_arg;

static bool IRAM_ATTR on_alarm(gptimer_handle_t timer, const gptimer_alarm_event_data_t *edata, void *ctx)
{
    // One-shot: the owner re-arms from its callback if it wants another alarm.
    gptimer_set_alarm_action(timer, NULL);
    return s_cb ? s_cb(edata->alarm_value, s_cb_arg) : false;
}

esp_err_t pdclock_init(void)
{
    if (s_timer) {
        return ESP_OK;
    }
    const gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = PDCLOCK_HZ,
        .intr_priority = 3,  // column timing jitter is ink placement error
    };
    ESP_RETURN_ON_ERROR(gptimer_new_timer(&cfg, &s_timer), TAG, "timer");
    const gptimer_event_callbacks_t cbs = {.on_alarm = on_alarm};
    ESP_RETURN_ON_ERROR(gptimer_register_event_callbacks(s_timer, &cbs, NULL), TAG, "callback");
    ESP_RETURN_ON_ERROR(gptimer_enable(s_timer), TAG, "enable");
    ESP_RETURN_ON_ERROR(gptimer_start(s_timer), TAG, "start");
    return ESP_OK;
}

uint64_t IRAM_ATTR pdclock_now(void)
{
    uint64_t v = 0;
    gptimer_get_raw_count(s_timer, &v);
    return v;
}

esp_err_t pdclock_set_alarm_callback(pdclock_alarm_cb_t cb, void *arg)
{
    ESP_RETURN_ON_FALSE(s_timer, ESP_ERR_INVALID_STATE, TAG, "not initialised");
    ESP_RETURN_ON_FALSE(!s_cb || s_cb == cb, ESP_ERR_INVALID_STATE, TAG, "alarm already owned");
    s_cb_arg = arg;
    s_cb = cb;
    return ESP_OK;
}

void IRAM_ATTR pdclock_alarm_at(uint64_t at)
{
    // Must be in internal RAM for the IRAM-safe gptimer API; a stack variable is.
    gptimer_alarm_config_t alarm = {
        .alarm_count = at,
        .flags.auto_reload_on_alarm = false,
    };
    gptimer_set_alarm_action(s_timer, &alarm);
}

void IRAM_ATTR pdclock_alarm_cancel(void)
{
    gptimer_set_alarm_action(s_timer, NULL);
}
