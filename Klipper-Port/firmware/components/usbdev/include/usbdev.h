// Native USB on J7 as a composite device with two CDC-ACM serial ports:
//   port 0 (…-if00): the Klipper MCU link
//   port 1 (…-if02): the data port (pass upload)
// The serial number is the chip's MAC, so /dev/serial/by-id/ names stay stable.
//
// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    USBDEV_PORT_KLIPPER = 0,
    USBDEV_PORT_DATA = 1,
    USBDEV_PORT_COUNT,
} usbdev_port_t;

esp_err_t usbdev_init(void);
// Reads what is available, waiting up to `timeout` for the first byte. Returns the number of bytes read.
size_t usbdev_read(usbdev_port_t port, uint8_t *buf, size_t len, TickType_t timeout);
// Queues and sends `len` bytes. Returns false if the host isn't connected or the data couldn't be queued in time.
bool usbdev_write(usbdev_port_t port, const uint8_t *buf, size_t len, TickType_t timeout);
// The host has the port open (DTR set) and the device is attached.
bool usbdev_connected(usbdev_port_t port);
// Increments each time the host closes the port or the cable is unplugged.
uint32_t usbdev_close_count(usbdev_port_t port);
// Times since boot the USB connection went down (TinyUSB's detach event: unplugged, or the host dropped or reset the
// port). The board's uptime and this tell a USB-only drop from a board reset.
uint32_t usbdev_detach_count(void);
// Detaches from the host cleanly (as if unplugged) and waits `settle` for it to notice. No-op before usbdev_init().
// A Raspberry Pi 3's USB copes badly with a device that just drops off the bus mid-traffic.
void usbdev_detach(TickType_t settle);
// usbdev_detach(), then restarts the chip.
void usbdev_detach_and_restart(TickType_t settle) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif
