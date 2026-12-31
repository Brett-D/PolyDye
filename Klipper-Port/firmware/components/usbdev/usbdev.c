// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "usbdev.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_default_config.h"
#include "tusb.h"

static const char *TAG = "usbdev";

static SemaphoreHandle_t s_rx_sem[USBDEV_PORT_COUNT];
static volatile bool s_dtr[USBDEV_PORT_COUNT];
static volatile bool s_attached;
static volatile uint32_t s_closes[USBDEV_PORT_COUNT];
static volatile uint32_t s_detaches;  // since boot (usbdev_detach_count())
static bool s_installed;

static void on_rx(int itf, cdcacm_event_t *event)
{
    if (itf >= 0 && itf < USBDEV_PORT_COUNT) {
        xSemaphoreGive(s_rx_sem[itf]);
    }
}

static void on_line_state(int itf, cdcacm_event_t *event)
{
    if (itf < 0 || itf >= USBDEV_PORT_COUNT) {
        return;
    }
    bool dtr = event->line_state_changed_data.dtr;
    if (s_dtr[itf] && !dtr) {
        s_closes[itf]++;
    }
    s_dtr[itf] = dtr;
    xSemaphoreGive(s_rx_sem[itf]);  // wake the reader so it notices
}

static void on_usb_event(tinyusb_event_t *event, void *arg)
{
    switch (event->id) {
    case TINYUSB_EVENT_ATTACHED:
        s_attached = true;
        break;
    case TINYUSB_EVENT_DETACHED:
        s_attached = false;
        s_detaches++;
        for (int i = 0; i < USBDEV_PORT_COUNT; i++) {
            if (s_dtr[i]) {
                s_closes[i]++;
            }
            s_dtr[i] = false;
            xSemaphoreGive(s_rx_sem[i]);
        }
        break;
    default:
        break;
    }
}

esp_err_t usbdev_init(void)
{
    for (int i = 0; i < USBDEV_PORT_COUNT; i++) {
        s_rx_sem[i] = xSemaphoreCreateBinary();
        ESP_RETURN_ON_FALSE(s_rx_sem[i], ESP_ERR_NO_MEM, TAG, "semaphore");
    }
    tinyusb_config_t cfg = TINYUSB_DEFAULT_CONFIG(on_usb_event);
    ESP_RETURN_ON_ERROR(tinyusb_driver_install(&cfg), TAG, "driver");
    for (int i = 0; i < USBDEV_PORT_COUNT; i++) {
        const tinyusb_config_cdcacm_t acm = {
            .cdc_port = (tinyusb_cdcacm_itf_t)i,
            .callback_rx = on_rx,
            .callback_line_state_changed = on_line_state,
        };
        ESP_RETURN_ON_ERROR(tinyusb_cdcacm_init(&acm), TAG, "cdc %d", i);
    }
    ESP_LOGI(TAG, "USB device started on J7 (2 serial ports)");
    s_installed = true;
    return ESP_OK;
}

size_t usbdev_read(usbdev_port_t port, uint8_t *buf, size_t len, TickType_t timeout)
{
    size_t got = 0;
    tinyusb_cdcacm_read((tinyusb_cdcacm_itf_t)port, buf, len, &got);
    if (got == 0 && timeout) {
        xSemaphoreTake(s_rx_sem[port], timeout);
        tinyusb_cdcacm_read((tinyusb_cdcacm_itf_t)port, buf, len, &got);
    }
    return got;
}

bool usbdev_write(usbdev_port_t port, const uint8_t *buf, size_t len, TickType_t timeout)
{
    if (!usbdev_connected(port)) {
        return false;
    }
    TickType_t start = xTaskGetTickCount();
    while (len) {
        size_t n = tinyusb_cdcacm_write_queue((tinyusb_cdcacm_itf_t)port, buf, len);
        buf += n;
        len -= n;
        tinyusb_cdcacm_write_flush((tinyusb_cdcacm_itf_t)port, 0);
        if (len) {
            if (xTaskGetTickCount() - start >= timeout || !usbdev_connected(port)) {
                return false;
            }
            vTaskDelay(1);
        }
    }
    return true;
}

bool usbdev_connected(usbdev_port_t port)
{
    return s_attached && s_dtr[port];
}

void usbdev_detach(TickType_t settle)
{
    if (!s_installed) {
        return;
    }
    tud_disconnect();  // drops the D+ pull-up: the host sees an orderly unplug
    vTaskDelay(settle);
}

void usbdev_detach_and_restart(TickType_t settle)
{
    usbdev_detach(settle);
    esp_restart();
}

uint32_t usbdev_close_count(usbdev_port_t port)
{
    return s_closes[port];
}

uint32_t usbdev_detach_count(void)
{
    return s_detaches;
}
