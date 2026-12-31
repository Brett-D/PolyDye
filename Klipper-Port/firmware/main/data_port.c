// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "data_port.h"

#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "fw_update.h"
#include "klipper_link.h"
#include "passstore.h"
#include "printcart_genwaveform.h"
#include "printcart_player.h"
#include "usbdev.h"

static const char *TAG = "dataport";

#define T_HELLO      0x01
#define T_PUT        0x10
#define T_DELETE     0x11
#define T_CLEAR      0x12
#define T_LIST       0x13
#define T_FW_BEGIN   0x20
#define T_FW_DATA    0x21
#define T_FW_END     0x22
#define T_FW_ABORT   0x23
#define T_FW_CONFIRM 0x24
#define T_REBOOT     0x25
#define T_OK         0x80
#define T_ERR        0xFF

#define PUT_HEADER     8
#define SMALL_MAX      64
#define FRAME_TIMEOUT  pdMS_TO_TICKS(3000)
#define MAX_PAYLOAD    (PUT_HEADER + 65535u * PRINTCART_NOZDATA_SZ)

static uint32_t s_crc_table[256];

static void crc_init(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) {
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        s_crc_table[i] = c;
    }
}

// zlib-compatible: start with crc = 0 and chain calls.
static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len)
{
    crc = ~crc;
    while (len--) {
        crc = s_crc_table[(crc ^ *buf++) & 0xff] ^ (crc >> 8);
    }
    return ~crc;
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

// Reads exactly `len` bytes, or fails after FRAME_TIMEOUT without progress.
static bool read_exact(uint8_t *buf, size_t len)
{
    TickType_t last = xTaskGetTickCount();
    while (len) {
        size_t n = usbdev_read(USBDEV_PORT_DATA, buf, len, pdMS_TO_TICKS(100));
        if (n) {
            buf += n;
            len -= n;
            last = xTaskGetTickCount();
        } else if (xTaskGetTickCount() - last > FRAME_TIMEOUT || !usbdev_connected(USBDEV_PORT_DATA)) {
            return false;
        }
    }
    return true;
}

static void send_frame(uint8_t type, uint8_t seq, const char *json)
{
    size_t len = strlen(json);
    uint8_t hdr[8] = {'P', 'D', type, seq};
    wr32(&hdr[4], (uint32_t)len);
    uint32_t crc = crc32_update(0, &hdr[2], 6);
    crc = crc32_update(crc, (const uint8_t *)json, len);
    uint8_t tail[4];
    wr32(tail, crc);
    usbdev_write(USBDEV_PORT_DATA, hdr, sizeof(hdr), pdMS_TO_TICKS(500));
    usbdev_write(USBDEV_PORT_DATA, (const uint8_t *)json, len, pdMS_TO_TICKS(2000));
    usbdev_write(USBDEV_PORT_DATA, tail, sizeof(tail), pdMS_TO_TICKS(500));
}

static void reply_error(uint8_t seq, const char *msg)
{
    char json[160];
    snprintf(json, sizeof(json), "{\"error\":\"%s\"}", msg);
    send_frame(T_ERR, seq, json);
}

static const char *cart_name(uint8_t cart)
{
    return cart == PASSSTORE_CART_BLACK ? "black" : "color";
}

static uint8_t current_cart(void)
{
    printcart_player_config_t cfg;
    printcart_player_get_config(&cfg);
    return (cfg.tpl == PRINTCART_TPL_BLACK_A || cfg.tpl == PRINTCART_TPL_BLACK_B) ? PASSSTORE_CART_BLACK
                                                                                   : PASSSTORE_CART_COLOR;
}

static void handle_hello(uint8_t seq)
{
    uint16_t count;
    uint32_t free_bytes;
    passstore_stats(&count, &free_bytes);
    const char *invalid = fw_update_last_invalid_version();
    char rolled_back[40] = "null";
    if (invalid) {
        snprintf(rolled_back, sizeof(rolled_back), "\"%s\"", invalid);
    }
    char json[384];
    snprintf(json, sizeof(json),
             "{\"protocol\":%d,\"firmware\":\"%s\",\"nozdata_size\":%d,\"cart\":\"%s\",\"passes\":%u,"
             "\"max_passes\":%d,\"free\":%lu,\"partition\":\"%s\",\"app_state\":\"%s\",\"rolled_back\":%s}",
             DATA_PORT_PROTOCOL, esp_app_get_description()->version, PRINTCART_NOZDATA_SZ,
             cart_name(current_cart()), count, PASSSTORE_MAX_PASSES, (unsigned long)free_bytes,
             fw_update_running_partition(), fw_update_state(), rolled_back);
    send_frame(T_OK, seq, json);
}

static void handle_list(uint8_t seq)
{
    passstore_pass_t *list = heap_caps_malloc(sizeof(passstore_pass_t) * PASSSTORE_MAX_PASSES, MALLOC_CAP_SPIRAM);
    if (!list) {
        reply_error(seq, "out of memory");
        return;
    }
    int n = passstore_list(list, PASSSTORE_MAX_PASSES);
    if (n > PASSSTORE_MAX_PASSES) {
        n = PASSSTORE_MAX_PASSES;
    }
    size_t cap = 32 + (size_t)n * 40;
    char *json = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (!json) {
        heap_caps_free(list);
        reply_error(seq, "out of memory");
        return;
    }
    size_t len = (size_t)snprintf(json, cap, "{\"passes\":[");
    for (int i = 0; i < n; i++) {
        len += (size_t)snprintf(json + len, cap - len, "%s[%u,%u,%u,%u,%u]", i ? "," : "", list[i].layer,
                                list[i].pass, list[i].columns, list[i].cart, list[i].flags);
    }
    snprintf(json + len, cap - len, "]}");
    send_frame(T_OK, seq, json);
    heap_caps_free(json);
    heap_caps_free(list);
}

// PUT: the header has already been read; streams the nozzle data straight into a PSRAM buffer.
static void handle_put(uint8_t seq, uint32_t length, uint32_t crc)
{
    uint8_t h[PUT_HEADER];
    if (length < PUT_HEADER || !read_exact(h, sizeof(h))) {
        reply_error(seq, "short PUT");
        return;
    }
    crc = crc32_update(crc, h, sizeof(h));
    uint16_t layer = rd16(&h[0]), pass = rd16(&h[2]), columns = rd16(&h[6]);
    uint8_t cart = h[4], flags = h[5];
    size_t bytes = (size_t)columns * PRINTCART_NOZDATA_SZ;
    bool sized = length == PUT_HEADER + bytes;
    uint8_t *data = sized ? passstore_alloc_buffer(bytes) : NULL;
    // Read the whole payload even on errors, so the stream stays in sync.
    size_t left = length - PUT_HEADER;
    uint8_t scratch[256];
    for (size_t off = 0; left;) {
        uint8_t *dst = data ? data + off : scratch;
        size_t chunk = data ? left : (left < sizeof(scratch) ? left : sizeof(scratch));
        if (chunk > 4096) {
            chunk = 4096;
        }
        if (!read_exact(dst, chunk)) {
            passstore_free_buffer(data);
            return;  // timed out mid-frame; the caller resyncs
        }
        crc = crc32_update(crc, dst, chunk);
        off += chunk;
        left -= chunk;
    }
    uint8_t tail[4];
    if (!read_exact(tail, sizeof(tail))) {
        passstore_free_buffer(data);
        return;
    }
    const char *err = NULL;
    if (rd32(tail) != crc) {
        err = "CRC mismatch";
    } else if (!sized) {
        err = "length doesn't match the column count";
    } else if (columns == 0) {
        err = "a pass needs at least one column";
    } else if (cart > PASSSTORE_CART_BLACK) {
        err = "unknown cartridge type";
    } else if (!data) {
        err = "out of PSRAM";
    }
    if (!err) {
        esp_err_t e = passstore_put(layer, pass, cart, flags, columns, data);
        if (e == ESP_ERR_INVALID_STATE) {
            err = "that pass is being printed";
        } else if (e != ESP_OK) {
            err = "pass table full";
        }
    }
    if (err) {
        passstore_free_buffer(data);
        reply_error(seq, err);
        return;
    }
    char json[96];
    snprintf(json, sizeof(json), "{\"stored\":[%u,%u],\"columns\":%u}", layer, pass, columns);
    send_frame(T_OK, seq, json);
}

// Reads and discards `len` bytes, to stay in sync after a frame we won't process.
static bool drain(size_t len)
{
    uint8_t scratch[256];
    while (len) {
        size_t chunk = len < sizeof(scratch) ? len : sizeof(scratch);
        if (!read_exact(scratch, chunk)) {
            return false;
        }
        len -= chunk;
    }
    return true;
}

// A firmware update or reboot holds the Klipper link's reservation (no passes) from FW_BEGIN until the reboot, an
// abort, an error, or the session being abandoned: the port closed or 30 s without a firmware request.
#define FW_IDLE_TIMEOUT pdMS_TO_TICKS(30000)
static bool s_fw_reserved;
static TickType_t s_fw_last;
static uint32_t s_fw_closes;

static void fw_session_touch(void)
{
    s_fw_last = xTaskGetTickCount();
}

static bool fw_session_reserve(void)
{
    if (!s_fw_reserved) {
        if (!klipper_link_reserve()) {
            return false;
        }
        s_fw_reserved = true;
        s_fw_closes = usbdev_close_count(USBDEV_PORT_DATA);
    }
    fw_session_touch();
    return true;
}

static void fw_session_end(void)
{
    fw_update_abort();
    if (s_fw_reserved) {
        klipper_link_release();
        s_fw_reserved = false;
    }
}

static void fw_session_check(void)
{
    if (s_fw_reserved && (xTaskGetTickCount() - s_fw_last > FW_IDLE_TIMEOUT ||
                          usbdev_close_count(USBDEV_PORT_DATA) != s_fw_closes)) {
        ESP_LOGW(TAG, "firmware update abandoned by the host");
        fw_session_end();
    }
}

// FW_DATA: the whole chunk is read and its CRC checked before anything is written to flash.
static uint8_t s_fw_buf[4 + FW_UPDATE_CHUNK_MAX + 4];

static void handle_fw_data(uint8_t seq, uint32_t length, uint32_t crc)
{
    if (length < 4 || length > 4 + FW_UPDATE_CHUNK_MAX) {
        if (drain((size_t)length + 4)) {
            reply_error(seq, "FW_DATA must carry 1 to 4096 bytes");
        }
        return;
    }
    if (!read_exact(s_fw_buf, length + 4)) {
        return;
    }
    crc = crc32_update(crc, s_fw_buf, length);
    if (rd32(&s_fw_buf[length]) != crc) {
        reply_error(seq, "CRC mismatch");
        return;
    }
    const char *err = NULL;
    if (fw_update_write(rd32(s_fw_buf), s_fw_buf + 4, length - 4, &err) != ESP_OK) {
        if (!fw_update_in_progress()) {
            fw_session_end();  // a flash write failure ended the update
        }
        reply_error(seq, err);
        return;
    }
    fw_session_touch();
    send_frame(T_OK, seq, "{}");
}

// Restarts the board for the host (after a firmware update). Waits for the host to close this port, which it does once
// it has the reply (up to 2 s), then leaves USB in an orderly way and gives the host time to notice before the chip
// restarts: a Raspberry Pi 3 has frozen when a USB device vanished or came back with ports still open.
static __attribute__((noreturn)) void reboot_cleanly(void)
{
    vTaskDelay(pdMS_TO_TICKS(50));  // let the reply go out
    const TickType_t start = xTaskGetTickCount();
    while (usbdev_connected(USBDEV_PORT_DATA) && xTaskGetTickCount() - start < pdMS_TO_TICKS(2000)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    usbdev_detach_and_restart(pdMS_TO_TICKS(500));
}

static void handle_fw_small(uint8_t type, uint8_t seq, const uint8_t *payload, uint32_t length)
{
    static const char *busy = "PolyDye is in use (passes queued, or boost or live output on); turn it off first";
    const char *err = NULL;
    char json[96];
    switch (type) {
    case T_FW_BEGIN: {
        if (length != 36) {
            reply_error(seq, "FW_BEGIN needs the size and SHA-256");
            return;
        }
        if (!fw_session_reserve()) {
            reply_error(seq, busy);
            return;
        }
        if (fw_update_begin(rd32(payload), payload + 4, &err) != ESP_OK) {
            fw_session_end();
            reply_error(seq, err);
            return;
        }
        fw_session_touch();
        snprintf(json, sizeof(json), "{\"partition\":\"%s\"}", esp_ota_get_next_update_partition(NULL)->label);
        send_frame(T_OK, seq, json);
        return;
    }
    case T_FW_END: {
        char version[32];
        if (fw_update_finish(version, sizeof(version), &err) != ESP_OK) {
            fw_session_end();
            reply_error(seq, err);
            return;
        }
        fw_session_touch();  // stays reserved until the REBOOT
        snprintf(json, sizeof(json), "{\"version\":\"%s\"}", version);
        send_frame(T_OK, seq, json);
        return;
    }
    case T_FW_ABORT:
        fw_session_end();
        send_frame(T_OK, seq, "{}");
        return;
    case T_FW_CONFIRM:
        if (fw_update_confirm(&err) != ESP_OK) {
            reply_error(seq, err);
            return;
        }
        snprintf(json, sizeof(json), "{\"app_state\":\"%s\"}", fw_update_state());
        send_frame(T_OK, seq, json);
        return;
    case T_REBOOT:
        if (fw_update_in_progress()) {
            reply_error(seq, "a firmware update is in progress; finish or abort it first");
            return;
        }
        if (!fw_session_reserve()) {
            reply_error(seq, busy);
            return;
        }
        send_frame(T_OK, seq, "{}");
        ESP_LOGW(TAG, "rebooting at the host's request");
        reboot_cleanly();
    default:
        reply_error(seq, "unknown request");
        return;
    }
}

static void data_task(void *arg)
{
    uint8_t magic = 0;
    for (;;) {
        fw_session_check();
        // Find "PD".
        uint8_t c;
        if (!usbdev_read(USBDEV_PORT_DATA, &c, 1, pdMS_TO_TICKS(500))) {
            continue;
        }
        if (!(magic == 'P' && c == 'D')) {
            magic = c;
            continue;
        }
        magic = 0;
        uint8_t h[6];
        if (!read_exact(h, sizeof(h))) {
            continue;
        }
        uint8_t type = h[0], seq = h[1];
        uint32_t length = rd32(&h[2]);
        uint32_t crc = crc32_update(0, h, sizeof(h));
        if (length > MAX_PAYLOAD) {
            reply_error(seq, "frame too long");
            continue;  // resync on the next "PD"
        }
        if (type == T_PUT) {
            handle_put(seq, length, crc);
            continue;
        }
        if (type == T_FW_DATA) {
            handle_fw_data(seq, length, crc);
            continue;
        }
        uint8_t payload[SMALL_MAX + 4];
        if (length > SMALL_MAX || !read_exact(payload, length + 4)) {
            reply_error(seq, "bad frame");
            continue;
        }
        crc = crc32_update(crc, payload, length);
        if (rd32(&payload[length]) != crc) {
            reply_error(seq, "CRC mismatch");
            continue;
        }
        switch (type) {
        case T_HELLO:
            handle_hello(seq);
            break;
        case T_LIST:
            handle_list(seq);
            break;
        case T_CLEAR: {
            char json[48];
            snprintf(json, sizeof(json), "{\"deleted\":%d}", passstore_clear());
            send_frame(T_OK, seq, json);
            break;
        }
        case T_DELETE: {
            if (length != 4) {
                reply_error(seq, "DELETE needs layer and pass");
                break;
            }
            esp_err_t e = passstore_delete(rd16(&payload[0]), rd16(&payload[2]));
            if (e == ESP_OK) {
                send_frame(T_OK, seq, "{}");
            } else {
                reply_error(seq, e == ESP_ERR_NOT_FOUND ? "no such pass" : "that pass is being printed");
            }
            break;
        }
        default:
            handle_fw_small(type, seq, payload, length);
            break;
        }
    }
}

esp_err_t data_port_start(void)
{
    crc_init();
    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(data_task, "dataport", 6144, NULL, 5, NULL, 0) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "task");
    return ESP_OK;
}
