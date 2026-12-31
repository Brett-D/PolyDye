#include "printcart_bus.h"

#include <string.h>
#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_private/gdma.h"
#include "esp_private/gdma_link.h"
#include "esp_private/periph_ctrl.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/gpio_ll.h"
#include "hal/lcd_ll.h"
#include "pdclock.h"
#include "soc/gpio_sig_map.h"
#include "soc/lcd_periph.h"

static const char *TAG = "cart_bus";

// Everything the ISR paths (start, abort, detach, done) touch lives in DRAM/IRAM, so they keep working
// while the flash cache is disabled.
static const DRAM_ATTR int s_pins[BOARD_CART_BUS_BITS] = BOARD_CART_PINS_INIT;

#define s_dev (&LCD_CAM)
// Slot index of a small all-zero buffer, sent before every attach to reset the LCD's output latch.
#define FLUSH_SLOT  PRINTCART_BUS_SLOTS
#define FLUSH_WORDS 4
// Slot index of an all-zero buffer timed with the pins detached, to measure the bus clock before a live run.
#define PROBE_SLOT  (PRINTCART_BUS_SLOTS + 1)
#define PROBE_WORDS 512
#define N_BUFS      (PRINTCART_BUS_SLOTS + 2)
static gdma_channel_handle_t s_chan;
static gdma_link_list_handle_t s_list[N_BUFS];
static intptr_t s_head[N_BUFS];
static uint16_t *s_buf[N_BUFS];
static intr_handle_t s_intr;
static printcart_bus_done_cb_t s_done_cb;
static void *s_done_arg;
static volatile int s_inflight = -1;
static volatile bool s_attached;
static uint32_t s_clock_hz;
static bool s_no_blank;  // stock bus setup: no blank cycles around a transfer
// The clock setting in the LCD registers, so an unchanged one isn't programmed again (the stock firmware sets its
// clock once at boot and never touches it); printcart_bus_reset_clock() programs it from scratch.
static printcart_lcd_clock_t s_applied;
static bool s_applied_valid;
// Timing of the transfer in flight and of the last completed one, for printcart_bus_measured_hz().
static int s_words[N_BUFS];
static volatile uint64_t s_xfer_start;
static volatile uint32_t s_last_ticks, s_last_words;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR lcd_isr(void *arg)
{
    int done_slot = -1;
    // Same lock as start/abort: a completion event left over from an aborted transfer was cleared there,
    // so it can't mark a newer transfer as finished.
    portENTER_CRITICAL_ISR(&s_lock);
    uint32_t status = lcd_ll_get_interrupt_status(s_dev);
    lcd_ll_clear_interrupt_status(s_dev, status);
    if ((status & LCD_LL_EVENT_TRANS_DONE) && s_inflight >= 0) {
        done_slot = s_inflight;
        s_inflight = -1;
        if (done_slot != FLUSH_SLOT) {
            s_last_ticks = (uint32_t)(pdclock_now() - s_xfer_start);
            s_last_words = (uint32_t)s_words[done_slot];
        }
    }
    portEXIT_CRITICAL_ISR(&s_lock);
    // The zero flush and the clock probe are the bus's own; only the player's slots go to it.
    if (done_slot >= 0 && done_slot < PRINTCART_BUS_SLOTS && s_done_cb) {
        s_done_cb(done_slot, s_done_arg);
    }
}

// Puts the LCD peripheral back to its reset state and sets every LCD setting up from scratch, so nothing an earlier
// clock setting or run left in its registers carries over. Bus idle only.
static void lcd_setup(void)
{
    PERIPH_RCC_ATOMIC() {
        // The function itself (the macro of the same name wants the reference-counted section): resetting the
        // peripheral again doesn't take another reference on it.
        (lcd_ll_reset_register)(0);
        lcd_ll_enable_clock(s_dev, true);
    }
    lcd_ll_reset(s_dev);
    lcd_ll_fifo_reset(s_dev);
    lcd_ll_enable_rgb_mode(s_dev, false);
    lcd_ll_enable_rgb_yuv_convert(s_dev, false);
    lcd_ll_set_data_wire_width(s_dev, 16);
    lcd_ll_set_dma_read_stride(s_dev, 16);
    lcd_ll_enable_swizzle(s_dev, false);
    lcd_ll_reverse_dma_data_bit_order(s_dev, false);
    lcd_ll_set_clock_idle_level(s_dev, false);
    lcd_ll_set_pixel_clock_edge(s_dev, false);
    // The number of words sent is set by the DMA buffer length.
    lcd_ll_enable_output_always_on(s_dev, true);
    lcd_ll_clear_interrupt_status(s_dev, UINT32_MAX);
    PERIPH_RCC_ATOMIC() {
        lcd_ll_enable_interrupt(s_dev, LCD_LL_EVENT_I80, s_intr != NULL);
    }
}

// Resets the LCD peripheral and programs clock setting `c` in full, then reads it back; a setting already in the
// registers is left alone unless `force`.
static esp_err_t apply_clock(const printcart_lcd_clock_t *c, bool force)
{
    ESP_RETURN_ON_FALSE(!printcart_bus_busy(), ESP_ERR_INVALID_STATE, TAG, "bus busy");
    ESP_RETURN_ON_FALSE(c->div_num >= 1 && c->div_num <= PRINTCART_LCD_DIV_MAX && c->pixel_div >= 1 &&
                            c->pixel_div <= PRINTCART_LCD_PIXEL_DIV_MAX,
                        ESP_ERR_INVALID_ARG, TAG, "clock setting");
    if (!force && s_applied_valid && s_applied.src == c->src && s_applied.div_num == c->div_num &&
        s_applied.pixel_div == c->pixel_div && s_applied.no_blank == c->no_blank) {
        return ESP_OK;
    }
    s_applied_valid = false;
    lcd_setup();
    const uint32_t sel = c->src == PRINTCART_LCD_SRC_XTAL ? 1 : 3;  // lcd_ll_select_clk_src()'s values
    const uint32_t div = c->div_num >= PRINTCART_LCD_DIV_MAX ? 0 : c->div_num;  // 0 is 256
    const uint32_t equ = c->pixel_div == 1, cnt = c->pixel_div == 1 ? 1 : c->pixel_div - 1u;
    // The whole register in one write, so it never holds a mix of the old and the new setting, not even between two
    // field writes (lcd_ll_set_group_clock_coeff() also asserts a divider of at least 2; the stock setting has 1).
    lcd_cam_lcd_clock_reg_t reg = {.val = s_dev->lcd_clock.val};
    reg.lcd_clk_sel = sel;
    reg.lcd_clkm_div_num = div;
    reg.lcd_clkm_div_a = 0;
    reg.lcd_clkm_div_b = 0;
    reg.lcd_clk_equ_sysclk = equ;
    reg.lcd_clkcnt_n = cnt;
    s_dev->lcd_clock.val = reg.val;
    // A few LCD clock cycles for the new setting to settle before the first transfer starts.
    esp_rom_delay_us(10);
    const lcd_cam_lcd_clock_reg_t back = {.val = s_dev->lcd_clock.val};
    if (back.lcd_clk_sel != sel || back.lcd_clkm_div_num != div || back.lcd_clk_equ_sysclk != equ ||
        back.lcd_clkcnt_n != cnt || !back.clk_en) {
        ESP_LOGE(TAG, "LCD clock register reads back 0x%08lx, not the setting just written (0x%08lx)",
                 (unsigned long)back.val, (unsigned long)reg.val);
        return ESP_ERR_INVALID_STATE;
    }
    s_clock_hz = printcart_lcd_clock_hz(c);
    s_no_blank = c->no_blank;
    s_applied = *c;
    s_applied_valid = true;
    return ESP_OK;
}

esp_err_t printcart_bus_set_clock(uint32_t hz, uint32_t *actual_hz)
{
    ESP_RETURN_ON_FALSE(hz >= PRINTCART_BUS_HZ_MIN && hz <= PRINTCART_BUS_HZ_DEFAULT, ESP_ERR_INVALID_ARG, TAG,
                        "bus clock %lu Hz out of range", (unsigned long)hz);
    const printcart_lcd_clock_t c = printcart_lcd_clock_for_hz(hz);
    ESP_RETURN_ON_ERROR(apply_clock(&c, false), TAG, "clock");
    if (actual_hz) {
        *actual_hz = s_clock_hz;
    }
    return ESP_OK;
}

esp_err_t printcart_bus_set_clock_stock(void)
{
    const printcart_lcd_clock_t c = printcart_lcd_clock_stock();
    return apply_clock(&c, false);
}

esp_err_t printcart_bus_reset_clock(void)
{
    ESP_RETURN_ON_FALSE(s_applied_valid || s_clock_hz, ESP_ERR_INVALID_STATE, TAG, "no clock set");
    const printcart_lcd_clock_t c = s_applied_valid ? s_applied : printcart_lcd_clock_for_hz(s_clock_hz);
    return apply_clock(&c, true);
}

uint32_t printcart_bus_get_clock(void)
{
    return s_clock_hz;
}

uint32_t printcart_bus_measured_hz(void)
{
    portENTER_CRITICAL_SAFE(&s_lock);
    uint32_t ticks = s_last_ticks, words = s_last_words;
    portEXIT_CRITICAL_SAFE(&s_lock);
    return ticks ? (uint32_t)((uint64_t)words * PDCLOCK_HZ / ticks) : 0;
}

void IRAM_ATTR printcart_bus_last_transfer(uint32_t *ticks, uint32_t *words)
{
    portENTER_CRITICAL_SAFE(&s_lock);
    *ticks = s_last_ticks;
    *words = s_last_words;
    portEXIT_CRITICAL_SAFE(&s_lock);
}

void printcart_bus_clear_measured(void)
{
    portENTER_CRITICAL_SAFE(&s_lock);
    s_last_ticks = s_last_words = 0;
    portEXIT_CRITICAL_SAFE(&s_lock);
}

uint16_t *printcart_bus_slot(int slot)
{
    return (slot >= 0 && slot < PRINTCART_BUS_SLOTS) ? s_buf[slot] : NULL;
}

static esp_err_t mount_buffer(int idx, int words)
{
    const gdma_buffer_mount_config_t mount = {
        .buffer = s_buf[idx],
        .length = (size_t)words * sizeof(uint16_t),
        .flags = {
            .mark_eof = 1,
            .mark_final = GDMA_FINAL_LINK_TO_NULL,
        },
    };
    ESP_RETURN_ON_ERROR(gdma_link_mount_buffers(s_list[idx], 0, &mount, 1, NULL), TAG, "mount");
    s_head[idx] = (intptr_t)gdma_link_get_head_addr(s_list[idx]);
    s_words[idx] = words;
    return ESP_OK;
}

esp_err_t printcart_bus_mount(int slot, int words)
{
    ESP_RETURN_ON_FALSE(slot >= 0 && slot < PRINTCART_BUS_SLOTS && words > 0 && words <= PRINTCART_BUS_SLOT_WORDS,
                        ESP_ERR_INVALID_ARG, TAG, "bad slot/length");
    ESP_RETURN_ON_FALSE(s_inflight != slot, ESP_ERR_INVALID_STATE, TAG, "slot in flight");
    return mount_buffer(slot, words);
}

static bool IRAM_ATTR start_buffer(int idx)
{
    bool started = false;
    portENTER_CRITICAL_SAFE(&s_lock);
    if (s_inflight < 0) {
        s_inflight = idx;
        lcd_ll_clear_interrupt_status(s_dev, LCD_LL_EVENT_TRANS_DONE);  // drop any stale completion
        lcd_ll_set_phase_cycles(s_dev, 0, 0, 1);
        if (s_no_blank) {
            lcd_ll_set_blank_cycles(s_dev, 0, 0);
        } else {
            lcd_ll_set_blank_cycles(s_dev, 1, 1);
        }
        lcd_ll_fifo_reset(s_dev);
        gdma_start(s_chan, s_head[idx]);
        esp_rom_delay_us(4);  // let the DMA fill the LCD FIFO before the bus starts clocking
        lcd_ll_start(s_dev);
        s_xfer_start = pdclock_now();
        started = true;
    }
    portEXIT_CRITICAL_SAFE(&s_lock);
    return started;
}

bool IRAM_ATTR printcart_bus_start(int slot)
{
    if (slot < 0 || slot >= PRINTCART_BUS_SLOTS) {
        return false;
    }
    return start_buffer(slot);
}

// Sends FLUSH_WORDS zeros (pins must be detached), so the LCD output latch is 0 even after an aborted column.
static esp_err_t flush_latch(void)
{
    ESP_RETURN_ON_FALSE(!s_attached, ESP_ERR_INVALID_STATE, TAG, "flush with pins attached");
    ESP_RETURN_ON_FALSE(start_buffer(FLUSH_SLOT), ESP_ERR_INVALID_STATE, TAG, "bus busy");
    // At the slowest clock (2.5 kHz) the flush takes 1.6 ms.
    for (int i = 0; i < 50 && printcart_bus_busy(); i++) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    if (printcart_bus_busy()) {
        printcart_bus_abort();
        ESP_LOGE(TAG, "zero flush never finished");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

bool IRAM_ATTR printcart_bus_busy(void)
{
    return s_inflight >= 0;
}

esp_err_t printcart_bus_probe(uint32_t *measured_hz)
{
    ESP_RETURN_ON_FALSE(!s_attached, ESP_ERR_INVALID_STATE, TAG, "clock probe with the pins attached");
    printcart_bus_clear_measured();
    ESP_RETURN_ON_FALSE(start_buffer(PROBE_SLOT), ESP_ERR_INVALID_STATE, TAG, "bus busy");
    // A few hundred us at the live clocks (so it waits without sleeping); 0.2 s at the slowest one.
    const int64_t limit_us = (int64_t)PROBE_WORDS * 3000000 / (s_clock_hz ? s_clock_hz : 1) + 2000;
    const int64_t start = esp_timer_get_time();
    while (printcart_bus_busy() && esp_timer_get_time() - start < limit_us) {
        if (limit_us > 20000) {
            vTaskDelay(1);
        } else {
            esp_rom_delay_us(5);
        }
    }
    if (printcart_bus_busy()) {
        printcart_bus_abort();
        ESP_LOGE(TAG, "clock probe never finished");
        return ESP_ERR_TIMEOUT;
    }
    *measured_hz = printcart_bus_measured_hz();
    return ESP_OK;
}

void IRAM_ATTR printcart_bus_abort(void)
{
    portENTER_CRITICAL_SAFE(&s_lock);
    lcd_ll_stop(s_dev);
    gdma_stop(s_chan);
    gdma_reset(s_chan);
    lcd_ll_fifo_reset(s_dev);
    lcd_ll_clear_interrupt_status(s_dev, LCD_LL_EVENT_TRANS_DONE);  // the aborted transfer's event, if any
    s_inflight = -1;
    portEXIT_CRITICAL_SAFE(&s_lock);
}

void IRAM_ATTR printcart_bus_detach(void)
{
    for (int i = 0; i < BOARD_CART_BUS_BITS; i++) {
        gpio_ll_set_level(&GPIO, s_pins[i], 0);
        esp_rom_gpio_connect_out_signal(s_pins[i], SIG_GPIO_OUT_IDX, false, false);
    }
    s_attached = false;
    if (s_inflight >= 0) {
        printcart_bus_abort();
    }
}

esp_err_t printcart_bus_attach(void)
{
    ESP_RETURN_ON_FALSE(!printcart_bus_busy(), ESP_ERR_INVALID_STATE, TAG, "bus busy");
    ESP_RETURN_ON_ERROR(flush_latch(), TAG, "zero flush");
    for (int i = 0; i < BOARD_CART_BUS_BITS; i++) {
        esp_rom_gpio_connect_out_signal(s_pins[i], lcd_periph_i80_signals.buses[0].data_sigs[i], false, false);
    }
    s_attached = true;
    for (int i = 0; i < BOARD_CART_BUS_BITS; i++) {
        if (gpio_get_level(s_pins[i])) {
            printcart_bus_detach();
            ESP_LOGE(TAG, "IO%d read HIGH after attaching the bus; detached", s_pins[i]);
            return ESP_ERR_INVALID_STATE;
        }
    }
    return ESP_OK;
}

bool printcart_bus_is_attached(void)
{
    return s_attached;
}

esp_err_t printcart_bus_init(printcart_bus_done_cb_t done_cb, void *arg)
{
    ESP_RETURN_ON_FALSE(!s_chan, ESP_ERR_INVALID_STATE, TAG, "already initialised");
    s_done_cb = done_cb;
    s_done_arg = arg;

    PERIPH_RCC_ACQUIRE_ATOMIC(lcd_periph_i80_signals.buses[0].module, ref_count) {
        if (ref_count == 0) {
            lcd_ll_enable_bus_clock(0, true);
            lcd_ll_reset_register(0);
        }
    }
    // Resets the peripheral again and sets every LCD setting up (lcd_setup()) along with the clock: the stock
    // firmware's, once, as the board's default (printcart_player's DEFAULT_CONFIG).
    ESP_RETURN_ON_ERROR(printcart_bus_set_clock_stock(), TAG, "clock");

    const gdma_channel_alloc_config_t chan_cfg = {.direction = GDMA_CHANNEL_DIRECTION_TX};
    ESP_RETURN_ON_ERROR(gdma_new_ahb_channel(&chan_cfg, &s_chan), TAG, "DMA channel");
    ESP_RETURN_ON_ERROR(gdma_connect(s_chan, GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_LCD, 0)), TAG, "DMA connect");
    // Slots are one-shot and re-sent without remounting, so the DMA must not touch the owner bits.
    const gdma_strategy_config_t strategy = {.owner_check = false, .auto_update_desc = false};
    ESP_RETURN_ON_ERROR(gdma_apply_strategy(s_chan, &strategy), TAG, "DMA strategy");
    const gdma_transfer_config_t xfer = {.max_data_burst_size = 32, .access_ext_mem = false};
    ESP_RETURN_ON_ERROR(gdma_config_transfer(s_chan, &xfer), TAG, "DMA transfer config");

    const gdma_link_list_config_t list_cfg = {.num_items = 1, .item_alignment = 4};
    for (int i = 0; i < N_BUFS; i++) {
        const int words = i == FLUSH_SLOT ? FLUSH_WORDS : i == PROBE_SLOT ? PROBE_WORDS : PRINTCART_BUS_SLOT_WORDS;
        s_buf[i] = heap_caps_aligned_calloc(4, words, sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        ESP_RETURN_ON_FALSE(s_buf[i], ESP_ERR_NO_MEM, TAG, "slot buffer");
        ESP_RETURN_ON_ERROR(gdma_new_link_list(&list_cfg, &s_list[i]), TAG, "DMA list");
        ESP_RETURN_ON_ERROR(mount_buffer(i, i < PRINTCART_BUS_SLOTS ? 2 : words), TAG, "mount");
    }

    PERIPH_RCC_ATOMIC() {
        lcd_ll_enable_interrupt(s_dev, LCD_LL_EVENT_I80, false);
    }
    lcd_ll_clear_interrupt_status(s_dev, UINT32_MAX);
    ESP_RETURN_ON_ERROR(esp_intr_alloc_intrstatus(lcd_periph_i80_signals.buses[0].irq_id,
                                                  ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LOWMED,
                                                  (uint32_t)lcd_ll_get_interrupt_status_reg(s_dev),
                                                  LCD_LL_EVENT_I80, lcd_isr, NULL, &s_intr),
                        TAG, "interrupt");
    PERIPH_RCC_ATOMIC() {
        lcd_ll_enable_interrupt(s_dev, LCD_LL_EVENT_I80, true);
    }

    // Reset the LCD's output latch to 0 with the pins still detached.
    ESP_RETURN_ON_ERROR(flush_latch(), TAG, "first transfer never finished");
    ESP_LOGI(TAG, "LCD_CAM bus ready at %lu Hz", (unsigned long)s_clock_hz);
    return ESP_OK;
}
