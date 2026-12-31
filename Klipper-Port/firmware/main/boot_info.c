// Why the board last reset and how long it has been up (see boot_info.h).
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "boot_info.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "boot";

// Kept by every reset but a power-on: the boot count since power-on, and the current boot's uptime, stamped every
// second, so the next boot knows how long this one ran. check covers magic and boots (the uptime changes too often).
#define BOOT_MAGIC 0x50444254u  // "PDBT"
typedef struct {
    uint32_t magic;
    uint32_t boots;
    uint32_t check;
    uint32_t uptime_s;
} rtc_boot_t;
static RTC_NOINIT_ATTR rtc_boot_t s_rtc;

static esp_reset_reason_t s_reason;
static uint32_t s_boots, s_prev_uptime_s;
static esp_timer_handle_t s_timer;

static uint32_t uptime_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

static void stamp(void *arg)
{
    s_rtc.uptime_s = uptime_s();
}

void boot_info_init(void)
{
    s_reason = esp_reset_reason();
    if (s_reason != ESP_RST_POWERON && s_rtc.magic == BOOT_MAGIC && s_rtc.check == ~(BOOT_MAGIC ^ s_rtc.boots)) {
        s_boots = s_rtc.boots + 1;
        s_prev_uptime_s = s_rtc.uptime_s;
    } else {
        s_boots = 1;
        s_prev_uptime_s = 0;
    }
    s_rtc.magic = BOOT_MAGIC;
    s_rtc.boots = s_boots;
    s_rtc.check = ~(BOOT_MAGIC ^ s_boots);
    s_rtc.uptime_s = 0;
    const esp_timer_create_args_t args = {.callback = stamp, .name = "boot_stamp"};
    if (esp_timer_create(&args, &s_timer) != ESP_OK || esp_timer_start_periodic(s_timer, 1000000) != ESP_OK) {
        ESP_LOGW(TAG, "can't keep the uptime in RTC memory: the next boot won't know how long this one ran");
    }
    if (s_prev_uptime_s) {
        ESP_LOGW(TAG, "reset: %s; boot %lu since power-on, the one before ran %lu s", boot_info_reason_name(s_reason),
                 (unsigned long)s_boots, (unsigned long)s_prev_uptime_s);
    } else {
        ESP_LOGI(TAG, "reset: %s; boot %lu since power-on", boot_info_reason_name(s_reason), (unsigned long)s_boots);
    }
}

void boot_info_get(boot_info_t *out)
{
    out->reason = (uint8_t)s_reason;
    out->uptime_s = uptime_s();
    out->boots = s_boots;
    out->prev_uptime_s = s_prev_uptime_s;
}

const char *boot_info_reason_name(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external pin";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "other watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "SDIO";
    case ESP_RST_USB: return "USB";
    case ESP_RST_JTAG: return "JTAG";
    case ESP_RST_EFUSE: return "eFuse error";
    case ESP_RST_PWR_GLITCH: return "power glitch";
    case ESP_RST_CPU_LOCKUP: return "CPU lock-up";
    default: return "unknown";
    }
}
