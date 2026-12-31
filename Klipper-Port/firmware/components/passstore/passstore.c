// This file is part of polydye-firmware. SPDX-License-Identifier: LicenseRef-NCL-1.0 (see NOTICE.md).
#include "passstore.h"

#include <string.h>
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "passstore";

typedef struct {
    passstore_pass_t pass;
    uint8_t *buf;
    uint8_t users;
    bool used;
} entry_t;

static entry_t *s_entries;  // PASSSTORE_MAX_PASSES, in PSRAM
static uint16_t s_count;
static SemaphoreHandle_t s_lock;

esp_err_t passstore_init(void)
{
    if (s_lock) {
        return ESP_OK;
    }
    s_entries = heap_caps_calloc(PASSSTORE_MAX_PASSES, sizeof(entry_t), MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(s_entries, ESP_ERR_NO_MEM, TAG, "no PSRAM for the pass table");
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "mutex");
    return ESP_OK;
}

uint8_t *passstore_alloc_buffer(size_t bytes)
{
    return heap_caps_malloc(bytes ? bytes : 1, MALLOC_CAP_SPIRAM);
}

void passstore_free_buffer(uint8_t *buf)
{
    heap_caps_free(buf);
}

static entry_t *find(uint16_t layer, uint16_t pass)
{
    for (int i = 0; i < PASSSTORE_MAX_PASSES; i++) {
        entry_t *e = &s_entries[i];
        if (e->used && e->pass.layer == layer && e->pass.pass == pass) {
            return e;
        }
    }
    return NULL;
}

static void drop(entry_t *e)
{
    heap_caps_free(e->buf);
    memset(e, 0, sizeof(*e));
    s_count--;
}

esp_err_t passstore_put(uint16_t layer, uint16_t pass, uint8_t cart, uint8_t flags, uint16_t columns, uint8_t *data)
{
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_INVALID_STATE, TAG, "not initialised");
    esp_err_t err = ESP_OK;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    entry_t *e = find(layer, pass);
    if (e && e->users) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        if (e) {
            drop(e);
        }
        e = NULL;
        for (int i = 0; i < PASSSTORE_MAX_PASSES && !e; i++) {
            if (!s_entries[i].used) {
                e = &s_entries[i];
            }
        }
        if (!e) {
            err = ESP_ERR_NO_MEM;
        } else {
            *e = (entry_t){
                .pass = {.layer = layer, .pass = pass, .columns = columns, .cart = cart, .flags = flags, .data = data},
                .buf = data,
                .used = true,
            };
            s_count++;
        }
    }
    xSemaphoreGive(s_lock);
    return err;
}

bool passstore_info(uint16_t layer, uint16_t pass, uint16_t *columns, uint8_t *cart)
{
    if (!s_lock) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    entry_t *e = find(layer, pass);
    if (e) {
        *columns = e->pass.columns;
        *cart = e->pass.cart;
    }
    xSemaphoreGive(s_lock);
    return e != NULL;
}

const passstore_pass_t *passstore_acquire(uint16_t layer, uint16_t pass)
{
    if (!s_lock) {
        return NULL;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    entry_t *e = find(layer, pass);
    if (e) {
        e->users++;
    }
    xSemaphoreGive(s_lock);
    return e ? &e->pass : NULL;
}

void passstore_release(const passstore_pass_t *p, bool printed)
{
    if (!p) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    entry_t *e = (entry_t *)((uint8_t *)p - offsetof(entry_t, pass));
    if (e->used && e->users) {
        e->users--;
        if (printed && !e->users && (e->pass.flags & PASSSTORE_FLAG_ONCE)) {
            drop(e);
        }
    }
    xSemaphoreGive(s_lock);
}

esp_err_t passstore_delete(uint16_t layer, uint16_t pass)
{
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_INVALID_STATE, TAG, "not initialised");
    esp_err_t err = ESP_OK;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    entry_t *e = find(layer, pass);
    if (!e) {
        err = ESP_ERR_NOT_FOUND;
    } else if (e->users) {
        err = ESP_ERR_INVALID_STATE;
    } else {
        drop(e);
    }
    xSemaphoreGive(s_lock);
    return err;
}

int passstore_clear(void)
{
    if (!s_lock) {
        return 0;
    }
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < PASSSTORE_MAX_PASSES; i++) {
        if (s_entries[i].used && !s_entries[i].users) {
            drop(&s_entries[i]);
            n++;
        }
    }
    xSemaphoreGive(s_lock);
    return n;
}

void passstore_stats(uint16_t *count, uint32_t *free_bytes)
{
    *count = s_count;
    *free_bytes = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
}

int passstore_list(passstore_pass_t *out, int max)
{
    if (!s_lock) {
        return 0;
    }
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < PASSSTORE_MAX_PASSES; i++) {
        if (s_entries[i].used) {
            if (n < max) {
                out[n] = s_entries[i].pass;
                out[n].data = NULL;
            }
            n++;
        }
    }
    xSemaphoreGive(s_lock);
    return n;
}
