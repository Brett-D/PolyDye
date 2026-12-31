#include "printcart_player.h"

#include <string.h>
#include "board.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "pdclock.h"
#include "printcart_bus.h"
#include "printcart_check.h"

static const char *TAG = "cart";

#define TICKS_PER_US             (PDCLOCK_HZ / 1000000)
#define ARM_TOKEN_WINDOW_US      (15 * 1000000LL)
#define ARM_DURATION_US          (300 * 1000000LL)
#define MAX_PERIOD_US            10000000  // 10 s: 1e8 clock ticks, well inside 32 bits
#define MAX_CONSECUTIVE_OVERRUNS 3
#define FIRE_MASK                ((uint16_t)(PRINTCART_OUT_F3 | PRINTCART_OUT_F5))

typedef enum {
    SLOT_FREE,
    SLOT_FILLING,
    SLOT_READY,
    SLOT_INFLIGHT,
} slot_state_t;

// The configuration after power-up (and after printcart_player_reset()): the stock PolyDye firmware's cartridge
// setup, color_b_late with a 6-word pulse (2.10 us) at its bus clock, which printcart_bus_init() sets at boot.
#define DEFAULT_CONFIG                                                                                                \
    {                                                                                                                \
        .tpl = PRINTCART_TPL_COLOR_B_LATE, .fire_words = PRINTCART_BASE_FIRE_WORDS, .output = PRINTCART_OUT_SIM,     \
        .slow_hz = 20000, .clock = PRINTCART_CLOCK_STOCK, .fire_gap = 0,                                             \
    }
static printcart_player_config_t s_cfg = DEFAULT_CONFIG;
static uint16_t s_tpl[PRINTCART_TEMPLATE_MAX_LEN];
static int s_tpl_len;
// The current run's template and fire pulse: the configured ones, copied when a run starts and read only by the run.
static uint16_t s_run_tpl[PRINTCART_TEMPLATE_MAX_LEN];
static int s_run_tpl_len;
static int s_run_fire_words;
// A spit's warm-up: its template and pulse, the warm-up columns still to render and to send, and their period. Every
// warm-up column is the same, so it is rendered and checked once when the run starts (s_warm_col) and copied.
static uint16_t s_warm_tpl[PRINTCART_TEMPLATE_MAX_LEN];
static int s_warm_tpl_len;
static int s_warm_words;
static uint16_t s_warm_col[PRINTCART_BUS_SLOT_WORDS];
static int s_warm_col_len;
static uint32_t s_warm_fill_left;
static volatile uint32_t s_warm_send_left;  // still to start, for the period switch
static uint32_t s_warm_total;               // the run's warm-up columns; they are the first ones completed
static uint64_t s_warm_period_q16;

static TaskHandle_t s_task;
static SemaphoreHandle_t s_start_sem;
static SemaphoreHandle_t s_idle_sem;
// Serializes configuration changes with run startup, so the configuration can't change between a run's checks
// and its start (configure refuses while a run is active).
static SemaphoreHandle_t s_ctl_lock;

// Run state, shared with the alarm and bus ISRs.
static volatile slot_state_t s_slot[PRINTCART_BUS_SLOTS];
static volatile int s_send_idx;
static int s_fill_idx;
static volatile bool s_running;
static bool s_reserved;  // printcart_player_reserve(): s_idle_sem is held by the self-test
// Bus clock checks since power-up (check_clock()), for printcart_player_get_status().
static uint32_t s_clock_probes, s_clock_resets, s_clock_refused, s_clock_probe_hz;
static volatile bool s_stop_req;
static volatile bool s_source_done;
static volatile bool s_waiting_trigger;
static volatile int s_consecutive_overruns;
static volatile bool s_slipped;  // an alarm passed without starting a column (see send_next_column)
static volatile printcart_fault_t s_slip_cause;  // why it did: PRINTCART_FAULT_NOT_READY or _BUS_BUSY
// A pass: each column belongs to its alarm, so a late or missed one stops the run. Spits and the test modes only count
// them.
static bool s_keep_position;
static printcart_output_t s_run_output;  // the current run's output mode, fixed when it starts
static printcart_timing_t s_timing;
static uint64_t s_period_q16;      // column period in 1/65536 clock ticks
static uint64_t s_start_clock;     // PRINTCART_TIMING_SCHEDULED
static uint32_t s_late_limit;      // ticks; a later scheduled column is a fault
static printcart_column_source_t s_source;
static void *s_source_ctx;
static volatile uint32_t s_sent, s_underruns, s_overruns, s_checks_failed, s_late_max;
static const char *volatile s_fault;
static volatile printcart_fault_t s_fault_code;
static uint32_t s_fill_max;  // slowest fill_slot() of the run, pdclock ticks
// A live column's time on the bus must lie between these per word (pdclock ticks, Q16), from the clock setting;
// s_word_ticks_q16 is the setting's own, s_word_ticks_gross_q16 1.5 times too fast. Columns outside are counted
// (printcart_column_clock()).
static uint32_t s_word_ticks_lo_q16, s_word_ticks_hi_q16, s_word_ticks_q16, s_word_ticks_gross_q16;
#define COLUMN_TIME_SLACK_TICKS (10 * TICKS_PER_US)  // start and interrupt latency on top of the words
static uint8_t s_clock_run;  // live columns outside the bounds in a row
static volatile uint32_t s_clock_outliers;  // in the current/last run
// Its outlier farthest from the setting: the distance, its time and its words.
static volatile uint32_t s_clock_worst_dev, s_clock_worst_ticks, s_clock_worst_words;
static int s_col_words;
static uint32_t s_col_us;

static volatile bool s_armed;
static int64_t s_armed_until;
static uint32_t s_arm_token;
static int64_t s_token_until;
static volatile bool s_run_live;  // the current run sends real fire pulses
static portMUX_TYPE s_arm_lock = portMUX_INITIALIZER_UNLOCKED;

// Checked before every live column, so disarming or the arming deadline stops a run that is already going.
static bool IRAM_ATTR live_authorized(void)
{
    portENTER_CRITICAL_SAFE(&s_arm_lock);
    bool ok = s_armed && esp_timer_get_time() < s_armed_until;
    portEXIT_CRITICAL_SAFE(&s_arm_lock);
    return ok;
}

static void IRAM_ATTR notify_task_isr(BaseType_t *woken)
{
    if (s_task) {
        vTaskNotifyGiveFromISR(s_task, woken);
    }
}

static volatile bool s_alarm_on;
static uint64_t s_next_q16;  // due time of the next column, 1/65536 clock ticks

// Column alarms on the board clock. Safe from ISRs. A stray alarm after alarm_stop() is ignored by on_alarm().
static void IRAM_ATTR alarm_start(uint64_t first_due_q16)
{
    s_next_q16 = first_due_q16;
    s_alarm_on = true;
    pdclock_alarm_at(first_due_q16 >> 16);
}

static void IRAM_ATTR alarm_stop(void)
{
    s_alarm_on = false;
    pdclock_alarm_cancel();
}

// Stops everything from any context: lines to GPIO LOW first, then the alarms, then disarm.
static void IRAM_ATTR fault(printcart_fault_t code, const char *reason)
{
    printcart_bus_detach();
    alarm_stop();
    s_armed = false;
    if (!s_fault) {
        s_fault = reason;
        s_fault_code = code;
    }
    s_stop_req = true;
}

static void IRAM_ATTR slip(printcart_fault_t cause)
{
    if (!s_slipped) {
        s_slipped = true;
        s_slip_cause = cause;
    }
}

// Starts the next column if it is ready and the bus is free, and returns whether it did. A miss (nothing ready, or the
// previous column still being sent) is counted; a pass then stops at its next column, a spit sends that column at its
// next alarm.
static bool IRAM_ATTR send_next_column(BaseType_t *woken)
{
    if (!s_running || s_stop_req) {
        return false;
    }
    if (printcart_bus_busy()) {
        s_overruns++;
        slip(PRINTCART_FAULT_BUS_BUSY);
        if (++s_consecutive_overruns >= MAX_CONSECUTIVE_OVERRUNS) {
            fault(PRINTCART_FAULT_BUS_STUCK, "bus stuck: previous column still sending");
            notify_task_isr(woken);
        }
        return false;
    }
    s_consecutive_overruns = 0;
    int i = s_send_idx;
    if (s_slot[i] != SLOT_READY) {
        if (!s_source_done) {
            s_underruns++;
            slip(PRINTCART_FAULT_NOT_READY);
        }
        notify_task_isr(woken);
        return false;
    }
    // A pass's column belongs to its own alarm. After a missed alarm (underrun or busy bus) every later column would
    // land a period late, in the wrong place, so stop instead. A miss after the last column is harmless.
    if (s_slipped && s_keep_position) {
        if (s_slip_cause == PRINTCART_FAULT_NOT_READY) {
            fault(PRINTCART_FAULT_NOT_READY, "a column wasn't ready at its time (columns prepared too slowly)");
        } else {
            fault(PRINTCART_FAULT_BUS_BUSY, "a column was due while the bus was still sending the previous one");
        }
        notify_task_isr(woken);
        return false;
    }
    if (s_run_live && !live_authorized()) {
        fault(PRINTCART_FAULT_DISARMED, "live output no longer armed (disarmed or the 5 minutes ran out)");
        notify_task_isr(woken);
        return false;
    }
    s_slot[i] = SLOT_INFLIGHT;
    if (!printcart_bus_start(i)) {
        s_slot[i] = SLOT_READY;
        s_overruns++;
        slip(PRINTCART_FAULT_BUS_BUSY);
        return false;
    }
    s_send_idx = (i + 1) % PRINTCART_BUS_SLOTS;
    return true;
}

static bool IRAM_ATTR on_alarm(uint64_t alarm, void *ctx)
{
    if (!s_alarm_on) {
        return false;
    }
    BaseType_t woken = pdFALSE;
    const uint64_t fired = pdclock_now();
    uint32_t late = (uint32_t)(fired - alarm);
    if (late > s_late_max) {
        s_late_max = late;
    }
    if (s_keep_position && late > s_late_limit) {
        fault(PRINTCART_FAULT_LATE, "column started too late");
        notify_task_isr(&woken);
        return woken == pdTRUE;
    }
    const bool sent = send_next_column(&woken);
    if (s_alarm_on && !s_stop_req) {
        // A warm-up column is followed by the next one a warm period later, the last one by the first spit column.
        // Counted in columns sent, so an alarm a spit skipped doesn't end the warm-up early.
        uint64_t step = s_period_q16;
        if (s_warm_send_left) {
            step = s_warm_period_q16;
            if (sent) {
                s_warm_send_left--;
            }
        }
        // A pass keeps its absolute column times. A run without a position to keep (a spit, the test modes) has its
        // next column a whole period after this alarm actually came, so a late column never brings the next one
        // closer than the period: its columns can come a little slower than asked, never faster.
        s_next_q16 = s_keep_position ? s_next_q16 + step : (fired << 16) + step;
        pdclock_alarm_at(s_next_q16 >> 16);
    }
    return woken == pdTRUE;
}

static void IRAM_ATTR on_bus_done(int slot, void *arg)
{
    if (!s_running) {
        return;  // a self-test or init transfer, not part of a run
    }
    BaseType_t woken = pdFALSE;
    s_slot[slot] = SLOT_FREE;
    s_sent++;
    if (s_run_live) {
        // A column that took noticeably shorter or longer than its clock setting says may have gone out at some other
        // rate; an isolated long one is interrupt latency (printcart_column_clock()).
        uint32_t ticks, words;
        printcart_bus_last_transfer(&ticks, &words);
        const uint32_t expected = (uint32_t)(((uint64_t)words * s_word_ticks_q16) >> 16);
        const uint32_t lo = (uint32_t)(((uint64_t)words * s_word_ticks_lo_q16) >> 16);
        const uint32_t hi = (uint32_t)((((uint64_t)words * s_word_ticks_hi_q16) >> 16) + COLUMN_TIME_SLACK_TICKS);
        const uint32_t gross = (uint32_t)(((uint64_t)words * s_word_ticks_gross_q16) >> 16);
        const printcart_column_clock_t c = printcart_column_clock(ticks, lo, hi, gross, &s_clock_run);
        if (c != PRINTCART_COLUMN_CLOCK_OK) {
            s_clock_outliers++;
            const uint32_t d = ticks > expected ? ticks - expected : expected - ticks;
            if (d >= s_clock_worst_dev) {
                s_clock_worst_dev = d;
                s_clock_worst_ticks = ticks;
                s_clock_worst_words = words;
            }
        }
        if (c == PRINTCART_COLUMN_CLOCK_FAULT) {
            fault(PRINTCART_FAULT_CLOCK, "a live column's time on the bus didn't match its clock setting");
        }
    }
    notify_task_isr(&woken);
    if (woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

void IRAM_ATTR printcart_player_trigger(void)
{
    if (!s_running || s_timing != PRINTCART_TIMING_TRIGGERED || !s_waiting_trigger) {
        return;
    }
    s_waiting_trigger = false;
    BaseType_t woken = pdFALSE;
    uint64_t now = pdclock_now();
    send_next_column(&woken);
    alarm_start((now << 16) + s_period_q16);
    if (woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

void IRAM_ATTR printcart_player_clock_tick(void)
{
    if (s_running && s_timing == PRINTCART_TIMING_EXT_CLOCK) {
        BaseType_t woken = pdFALSE;
        send_next_column(&woken);
        if (woken == pdTRUE) {
            portYIELD_FROM_ISR();
        }
    }
}

static int render(const uint16_t *tpl, int len, const uint8_t *nozdata, bool fire, uint16_t *out, int out_max)
{
    if (len <= 0 || out_max < PRINTCART_WAVEFORM_WORDS(len)) {
        return -1;
    }
    int n = printcart_generate_waveform(out, tpl, nozdata, len);
    if (!fire) {
        for (int i = 0; i < n; i++) {
            out[i] &= (uint16_t)~FIRE_MASK;
        }
    }
    return n;
}

int printcart_player_render(const uint8_t *nozdata, bool fire, uint16_t *out, int out_max)
{
    return render(s_tpl, s_tpl_len, nozdata, fire, out, out_max);
}

static bool output_fires(void)
{
    // SIM keeps the fire bits so the generated waveform is exactly what LIVE would send.
    return s_run_output == PRINTCART_OUT_LIVE || s_run_output == PRINTCART_OUT_SIM;
}

// Renders and checks the next column into slot `idx`. Returns false if the source is exhausted or on a fault.
static bool fill_slot(int idx)
{
    const uint64_t t0 = pdclock_now();
    uint16_t *buf = printcart_bus_slot(idx);
    int n;
    if (s_warm_fill_left > 0) {
        // A spit's warm-up columns come first: all the same, rendered and checked once when the run started. Rendering
        // and checking each one takes longer than the bus needs to send it at the warm-up's short period.
        s_warm_fill_left--;
        s_slot[idx] = SLOT_FILLING;
        memcpy(buf, s_warm_col, (size_t)s_warm_col_len * sizeof(buf[0]));
        n = s_warm_col_len;
    } else {
        uint8_t noz[PRINTCART_NOZDATA_SZ] = {0};
        if (!s_source(noz, s_source_ctx)) {
            s_source_done = true;
            return false;
        }
        s_slot[idx] = SLOT_FILLING;
        n = render(s_run_tpl, s_run_tpl_len, noz, output_fires(), buf, PRINTCART_BUS_SLOT_WORDS);
        printcart_check_result_t check = n > 0 ? printcart_check_waveform(buf, n, s_run_fire_words)
                                               : PRINTCART_CHECK_EMPTY;
        if (check != PRINTCART_CHECK_OK) {
            s_checks_failed++;
            s_slot[idx] = SLOT_FREE;
            ESP_LOGE(TAG, "column %lu failed the safety check: %s", (unsigned long)(s_sent + 1),
                     printcart_check_str(check));
            fault(PRINTCART_FAULT_CHECK, "waveform failed the safety check");
            return false;
        }
    }
    if (s_run_output == PRINTCART_OUT_SIM) {
        s_slot[idx] = SLOT_FREE;
        s_sent++;
    } else if (printcart_bus_mount(idx, n) != ESP_OK) {
        s_slot[idx] = SLOT_FREE;
        fault(PRINTCART_FAULT_DMA, "DMA mount failed");
        return false;
    } else {
        s_slot[idx] = SLOT_READY;
    }
    const uint32_t took = (uint32_t)(pdclock_now() - t0);
    if (took > s_fill_max) {
        s_fill_max = took;
    }
    return true;
}

static void fill_free_slots(void)
{
    while (!s_source_done && !s_stop_req && s_slot[s_fill_idx] == SLOT_FREE) {
        if (!fill_slot(s_fill_idx)) {
            return;
        }
        if (s_run_output != PRINTCART_OUT_SIM) {
            s_fill_idx = (s_fill_idx + 1) % PRINTCART_BUS_SLOTS;
        }
    }
}

static bool all_slots_free(void)
{
    for (int i = 0; i < PRINTCART_BUS_SLOTS; i++) {
        if (s_slot[i] != SLOT_FREE) {
            return false;
        }
    }
    return true;
}

static void run_once(void)
{
    const bool use_bus = s_run_output != PRINTCART_OUT_SIM;
    if (use_bus) {
        if (printcart_bus_attach() != ESP_OK) {
            fault(PRINTCART_FAULT_ATTACH, "bus attach failed");
        } else if (s_timing != PRINTCART_TIMING_EXT_CLOCK) {
            fill_free_slots();  // prefill before the first column is due
            if (s_timing == PRINTCART_TIMING_FREE_RUN) {
                alarm_start((pdclock_now() + TICKS_PER_US) << 16);  // first column 1 us from now
            } else if (s_timing == PRINTCART_TIMING_SCHEDULED) {
                alarm_start(s_start_clock << 16);
            } else {
                s_waiting_trigger = true;
            }
        }
    }
    while (!s_stop_req) {
        fill_free_slots();
        if (s_source_done && all_slots_free() && !printcart_bus_busy()) {
            break;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));
    }
    if (use_bus) {
        alarm_stop();
        for (int i = 0; i < 200 && printcart_bus_busy(); i++) {
            vTaskDelay(1);
        }
        printcart_bus_detach();
    }
    s_waiting_trigger = false;
    // The clock outliers as this run left them: once it is no longer running, printcart_player_reset() may clear them.
    const uint32_t outliers = s_clock_outliers, worst_ticks = s_clock_worst_ticks, worst_words = s_clock_worst_words;
    const uint32_t bus_hz = printcart_bus_get_clock();
    s_running = false;
    if (s_fault) {
        ESP_LOGE(TAG, "run stopped: %s", s_fault);
    }
    ESP_LOGI(TAG, "run finished: %lu columns, %lu underruns, %lu overruns, slowest column preparation %lu us",
             (unsigned long)s_sent, (unsigned long)s_underruns, (unsigned long)s_overruns,
             (unsigned long)(s_fill_max / TICKS_PER_US));
    if (outliers && worst_ticks) {
        ESP_LOGW(TAG, "%lu live column(s) measured outside the clock bounds, the worst at %lu Hz (set %lu Hz): "
                      "interrupt latency unless %d come in a row",
                 (unsigned long)outliers, (unsigned long)((uint64_t)worst_words * PDCLOCK_HZ / worst_ticks),
                 (unsigned long)bus_hz, PRINTCART_COLUMN_CLOCK_RUN);
    }
}

static void run_task(void *arg)
{
    for (;;) {
        xSemaphoreTake(s_start_sem, portMAX_DELAY);
        run_once();
        xSemaphoreGive(s_idle_sem);
    }
}

static esp_err_t rebuild_template(const printcart_player_config_t *cfg, uint16_t *tpl, int *len)
{
    ESP_RETURN_ON_FALSE(printcart_template_selectable(cfg->tpl), ESP_ERR_NOT_SUPPORTED, TAG,
                        "only color_b_late, black_a and black_b are left");
    ESP_RETURN_ON_FALSE(cfg->clock == PRINTCART_CLOCK_STOCK, ESP_ERR_NOT_SUPPORTED, TAG,
                        "only the stock bus clock is left");
    ESP_RETURN_ON_FALSE(cfg->fire_gap >= 0 && cfg->fire_gap <= PRINTCART_FIRE_GAP_MAX_WORDS, ESP_ERR_INVALID_ARG, TAG,
                        "fire gap must be 0..%d words", PRINTCART_FIRE_GAP_MAX_WORDS);
    int n = printcart_template_build_gap(tpl, PRINTCART_TEMPLATE_MAX_LEN, cfg->tpl, cfg->fire_words, cfg->fire_gap);
    ESP_RETURN_ON_FALSE(n > 0, ESP_ERR_INVALID_ARG, TAG, "fire pulse must be %d..%d words", PRINTCART_MIN_FIRE_WORDS,
                        PRINTCART_MAX_FIRE_WORDS);
    *len = n;
    return ESP_OK;
}

static void ctl_lock(void)
{
    if (s_ctl_lock) {
        xSemaphoreTake(s_ctl_lock, portMAX_DELAY);
    }
}

static void ctl_unlock(void)
{
    if (s_ctl_lock) {
        xSemaphoreGive(s_ctl_lock);
    }
}

static esp_err_t configure_locked(const printcart_player_config_t *cfg)
{
    ESP_RETURN_ON_FALSE(!s_running, ESP_ERR_INVALID_STATE, TAG, "stop the run first");
    ESP_RETURN_ON_FALSE(!s_reserved, ESP_ERR_INVALID_STATE, TAG, "the self-test is using the bus");
    ESP_RETURN_ON_FALSE(cfg->slow_hz >= PRINTCART_BUS_HZ_MIN && cfg->slow_hz <= 100000, ESP_ERR_INVALID_ARG, TAG,
                        "slow clock must be %d..100000 Hz", PRINTCART_BUS_HZ_MIN);
    uint16_t tpl[PRINTCART_TEMPLATE_MAX_LEN];
    int len;
    ESP_RETURN_ON_ERROR(rebuild_template(cfg, tpl, &len), TAG, "template");
    if (cfg->tpl != s_cfg.tpl || cfg->fire_words != s_cfg.fire_words || cfg->output != s_cfg.output ||
        cfg->slow_hz != s_cfg.slow_hz || cfg->clock != s_cfg.clock || cfg->fire_gap != s_cfg.fire_gap) {
        printcart_player_disarm();
    }
    memcpy(s_tpl, tpl, sizeof(tpl));
    s_tpl_len = len;
    s_cfg = *cfg;
    return ESP_OK;
}

esp_err_t printcart_player_configure(const printcart_player_config_t *cfg)
{
    ctl_lock();
    esp_err_t err = configure_locked(cfg);
    ctl_unlock();
    return err;
}

static esp_err_t set_field(printcart_player_config_t *cfg_out, printcart_config_field_t field, uint32_t value)
{
    printcart_player_config_t cfg = *cfg_out;
    esp_err_t err = ESP_OK;
    switch (field) {
    case PRINTCART_CFG_TEMPLATE:
        cfg.tpl = (printcart_template_id_t)value;
        break;
    case PRINTCART_CFG_FIRE_WORDS:
        cfg.fire_words = (int)value;
        break;
    case PRINTCART_CFG_OUTPUT:
        cfg.output = (printcart_output_t)value;
        if (value > PRINTCART_OUT_LIVE) {
            err = ESP_ERR_INVALID_ARG;
        }
        break;
    case PRINTCART_CFG_SLOW_HZ:
        cfg.slow_hz = value;
        break;
    case PRINTCART_CFG_CLOCK:
        // Only the stock clock is left (ours and half were removed): kept so its setting can be refused clearly.
        cfg.clock = (printcart_clock_t)value;
        err = value == PRINTCART_CLOCK_STOCK ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
        break;
    case PRINTCART_CFG_FIRE_GAP:
        cfg.fire_gap = (int)value;
        err = value <= PRINTCART_FIRE_GAP_MAX_WORDS ? ESP_OK : ESP_ERR_INVALID_ARG;
        break;
    default:
        err = ESP_ERR_INVALID_ARG;
        break;
    }
    if (err == ESP_OK) {
        *cfg_out = cfg;
    }
    return err;
}

static esp_err_t player_set(printcart_config_field_t field, uint32_t value, bool limited)
{
    ctl_lock();
    printcart_player_config_t cfg = s_cfg;
    esp_err_t err = set_field(&cfg, field, value);
    if (err == ESP_OK && limited) {
        printcart_player_config_t live = cfg;
        live.output = PRINTCART_OUT_LIVE;
        if (printcart_player_pulse_ns(&live) > PRINTCART_MAX_FIRE_NS) {
            err = ESP_ERR_INVALID_SIZE;
        }
    }
    if (err == ESP_OK) {
        err = configure_locked(&cfg);
    }
    ctl_unlock();
    return err;
}

esp_err_t printcart_player_set(printcart_config_field_t field, uint32_t value)
{
    return player_set(field, value, false);
}

esp_err_t printcart_player_set_limited(printcart_config_field_t field, uint32_t value)
{
    return player_set(field, value, true);
}

esp_err_t printcart_player_reset(void)
{
    ctl_lock();
    const printcart_player_config_t cfg = DEFAULT_CONFIG;
    esp_err_t err = configure_locked(&cfg);  // refuses while a run is active or the self-test holds the bus
    if (err == ESP_OK) {
        printcart_player_disarm();
        s_sent = s_underruns = s_overruns = s_checks_failed = s_late_max = 0;
    s_clock_outliers = s_clock_worst_dev = s_clock_worst_ticks = s_clock_worst_words = 0;
    s_clock_run = 0;
        s_clock_outliers = s_clock_worst_dev = s_clock_worst_ticks = s_clock_worst_words = 0;
        s_fault = NULL;
        s_fault_code = PRINTCART_FAULT_NONE;
        s_fill_max = 0;
        s_warm_send_left = s_warm_total = 0;
        s_col_us = 0;
        printcart_bus_clear_measured();
    }
    ctl_unlock();
    return err;
}

esp_err_t printcart_player_check_limit(void)
{
    ctl_lock();
    printcart_player_config_t live = s_cfg;
    ctl_unlock();
    live.output = PRINTCART_OUT_LIVE;
    return printcart_player_pulse_ns(&live) > PRINTCART_MAX_FIRE_NS ? ESP_ERR_INVALID_SIZE : ESP_OK;
}

void printcart_player_get_config(printcart_player_config_t *cfg)
{
    *cfg = s_cfg;
}

uint32_t printcart_player_arm_request(void)
{
    s_arm_token = 1000 + esp_random() % 9000;
    s_token_until = esp_timer_get_time() + ARM_TOKEN_WINDOW_US;
    return s_arm_token;
}

esp_err_t printcart_player_arm_confirm(uint32_t token)
{
    bool ok = s_arm_token != 0 && token == s_arm_token && esp_timer_get_time() < s_token_until;
    s_arm_token = 0;
    ESP_RETURN_ON_FALSE(ok, ESP_ERR_INVALID_ARG, TAG, "wrong or expired arm token");
    portENTER_CRITICAL(&s_arm_lock);
    s_armed_until = esp_timer_get_time() + ARM_DURATION_US;
    s_armed = true;
    portEXIT_CRITICAL(&s_arm_lock);
    ESP_LOGW(TAG, "ARMED: live output can fire the nozzles for the next 5 minutes");
    return ESP_OK;
}

void printcart_player_arm_persistent(void)
{
    portENTER_CRITICAL(&s_arm_lock);
    s_armed_until = INT64_MAX;
    s_armed = true;
    portEXIT_CRITICAL(&s_arm_lock);
    s_arm_token = 0;
    ESP_LOGW(TAG, "ARMED by the Klipper link: live output can fire the nozzles until disabled");
}

void printcart_player_disarm(void)
{
    if (s_armed) {
        ESP_LOGI(TAG, "disarmed");
    }
    portENTER_CRITICAL(&s_arm_lock);
    s_armed = false;
    portEXIT_CRITICAL(&s_arm_lock);
    s_arm_token = 0;
}

static bool armed_now(void)
{
    if (s_armed && !live_authorized()) {
        printcart_player_disarm();
    }
    return s_armed;
}

bool printcart_player_is_armed(void)
{
    return armed_now();
}

uint32_t printcart_player_bus_hz(const printcart_player_config_t *cfg)
{
    if (cfg->output == PRINTCART_OUT_SLOW) {
        return cfg->slow_hz;
    }
    return printcart_clock_hz(cfg->clock);
}

uint32_t printcart_player_pulse_ns(const printcart_player_config_t *cfg)
{
    return printcart_pulse_ns(cfg->fire_words, printcart_player_bus_hz(cfg));
}

uint32_t printcart_player_min_period_ticks(void)
{
    return printcart_min_period_us(s_tpl_len, printcart_player_bus_hz(&s_cfg)) * TICKS_PER_US;
}

// Shared by printcart_player_start(), printcart_player_start_at() and printcart_player_start_spit(). period_q16 is
// in 1/65536 clock ticks; spit has a spit test's options, or is NULL. Runs under ctl_lock (see start_run).
static esp_err_t start_run_locked(printcart_column_source_t source, void *ctx, printcart_timing_t timing,
                                  uint64_t period_q16, uint64_t start_clock, const printcart_spit_opts_t *spit);

// The clock a run uses: the stock firmware's, set once (printcart_bus_set_clock_stock() changes nothing when it is
// already set), or the slow probe clock of PRINTCART_OUT_SLOW. *bus_hz is the rate it runs at.
static esp_err_t set_run_clock(uint32_t *bus_hz)
{
    *bus_hz = printcart_player_bus_hz(&s_cfg);
    if (s_cfg.output != PRINTCART_OUT_SLOW) {
        return printcart_bus_set_clock_stock();
    }
    return printcart_bus_set_clock(*bus_hz, bus_hz);
}

// Before a live run: measures the bus clock just set (nothing reaches the cartridge) and, if it is off, sets it up
// again and measures again, up to CLOCK_SETUPS times in all. ESP_ERR_INVALID_RESPONSE if it is still off: nothing may
// fire at some other rate. Also sets the bounds each live column's time on the bus is checked against.
#define CLOCK_SETUPS 3
static esp_err_t check_clock(void)
{
    for (int attempt = 1;; attempt++) {
        const uint32_t nominal = printcart_bus_get_clock();
        uint32_t measured = 0;
        esp_err_t err = printcart_bus_probe(&measured);
        s_clock_probes++;
        s_clock_probe_hz = measured;
        if (err == ESP_OK && printcart_bus_hz_ok(measured, nominal)) {
            if (attempt > 1) {
                ESP_LOGW(TAG, "bus clock right after setting it up again: %lu Hz (set %lu Hz)",
                         (unsigned long)measured, (unsigned long)nominal);
            }
            const uint64_t word_q16 = ((uint64_t)PDCLOCK_HZ << 16) / nominal;
            s_word_ticks_q16 = (uint32_t)word_q16;
            s_word_ticks_gross_q16 = (uint32_t)(word_q16 * 2 / 3);
            s_word_ticks_lo_q16 = (uint32_t)(word_q16 * 100 / (100 + PRINTCART_BUS_HZ_FAST_PCT));
            s_word_ticks_hi_q16 = (uint32_t)(word_q16 * 100 / (100 - PRINTCART_BUS_HZ_SLOW_PCT));
            return ESP_OK;
        }
        ESP_LOGE(TAG, "bus clock measured %lu Hz, but it is set to %lu Hz%s", (unsigned long)measured,
                 (unsigned long)nominal, attempt < CLOCK_SETUPS ? "; setting it up again" : "; nothing fires");
        if (attempt >= CLOCK_SETUPS) {
            s_clock_refused++;
            return ESP_ERR_INVALID_RESPONSE;
        }
        s_clock_resets++;
        if (printcart_bus_reset_clock() != ESP_OK) {
            s_clock_refused++;
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
}

static esp_err_t start_run_locked(printcart_column_source_t source, void *ctx, printcart_timing_t timing,
                                  uint64_t period_q16, uint64_t start_clock, const printcart_spit_opts_t *spit)
{
    const uint32_t warm_columns = spit ? spit->warm_columns : 0;
    const uint64_t warm_q16 = warm_columns ? (uint64_t)spit->warm_period_ticks << 16 : 0;
    ESP_RETURN_ON_FALSE(printcart_player_ready(), ESP_ERR_INVALID_STATE, TAG, "cartridge driver not running");
    ESP_RETURN_ON_FALSE(source, ESP_ERR_INVALID_ARG, TAG, "no column source");
    ESP_RETURN_ON_FALSE(xSemaphoreTake(s_idle_sem, 0) == pdTRUE, ESP_ERR_INVALID_STATE, TAG, "a run is active");
    esp_err_t err = ESP_OK;
    // No run is active (the idle semaphore is ours), so the run template is free to set.
    s_run_fire_words = s_cfg.fire_words;
    memcpy(s_run_tpl, s_tpl, sizeof(s_run_tpl));
    s_run_tpl_len = s_tpl_len;
    if (warm_columns) {
        const uint32_t warm_ns = printcart_pulse_ns(spit->warm_words, printcart_player_bus_hz(&s_cfg));
        s_warm_words = spit->warm_words;
        s_warm_tpl_len = printcart_template_build_warm(s_warm_tpl, PRINTCART_TEMPLATE_MAX_LEN, s_cfg.tpl,
                                                       spit->warm_words);
        if (warm_ns > PRINTCART_WARM_MAX_NS) {
            err = ESP_ERR_INVALID_SIZE;
            ESP_LOGE(TAG, "warm-up pulse %lu ns is longer than %d ns", (unsigned long)warm_ns, PRINTCART_WARM_MAX_NS);
        } else if (!printcart_warm_duty_ok(warm_ns, spit->warm_period_ticks / TICKS_PER_US)) {
            err = ESP_ERR_INVALID_SIZE;
            ESP_LOGE(TAG, "warm-up pulse %lu ns every %lu us is over the warm-up's heater duty (%d ppm)",
                     (unsigned long)warm_ns, (unsigned long)(spit->warm_period_ticks / TICKS_PER_US),
                     PRINTCART_WARM_MAX_DUTY_PPM);
        } else if (s_warm_tpl_len <= 0) {
            err = ESP_ERR_INVALID_ARG;
            ESP_LOGE(TAG, "warm-up pulse must be 1..%d words", PRINTCART_WARM_MAX_WORDS);
        } else {
            // The run's one warm-up column (every nozzle), rendered and checked here; fill_slot() copies it.
            uint8_t noz[PRINTCART_NOZDATA_SZ];
            memset(noz, 0xFF, sizeof(noz));
            const bool fires = s_cfg.output == PRINTCART_OUT_LIVE || s_cfg.output == PRINTCART_OUT_SIM;
            s_warm_col_len = render(s_warm_tpl, s_warm_tpl_len, noz, fires, s_warm_col, PRINTCART_BUS_SLOT_WORDS);
            printcart_check_result_t check = s_warm_col_len > 0
                                                 ? printcart_check_waveform(s_warm_col, s_warm_col_len, s_warm_words)
                                                 : PRINTCART_CHECK_EMPTY;
            if (check != PRINTCART_CHECK_OK) {
                err = ESP_ERR_INVALID_ARG;
                ESP_LOGE(TAG, "the warm-up column failed the safety check: %s", printcart_check_str(check));
            }
        }
    }
    if (err == ESP_OK && s_cfg.output == PRINTCART_OUT_LIVE) {
        if (!armed_now()) {
            err = ESP_ERR_INVALID_STATE;
            ESP_LOGE(TAG, "live output needs `cart arm` first");
        } else if (!board_boost_get()) {
            err = ESP_ERR_INVALID_STATE;
            ESP_LOGE(TAG, "live output needs the boost on");
        } else {
            // The rails need time to come up after the boost turns on before the first live column.
            int64_t now_us = esp_timer_get_time();
            int64_t first_us = timing == PRINTCART_TIMING_SCHEDULED
                                   ? now_us + (int64_t)(start_clock - pdclock_now()) / TICKS_PER_US
                                   : now_us;
            if (first_us < board_boost_on_since_us() + BOARD_BOOST_SETTLE_US) {
                err = ESP_ERR_NOT_FINISHED;
                ESP_LOGE(TAG, "live output less than %d ms after the boost turned on", BOARD_BOOST_SETTLE_US / 1000);
            } else if (printcart_pulse_ns(s_run_fire_words, printcart_player_bus_hz(&s_cfg)) > PRINTCART_MAX_FIRE_NS) {
                err = ESP_ERR_INVALID_SIZE;
                ESP_LOGE(TAG, "fire pulse %lu ns is longer than %d ns",
                         (unsigned long)printcart_pulse_ns(s_run_fire_words, printcart_player_bus_hz(&s_cfg)),
                         PRINTCART_MAX_FIRE_NS);
            }
        }
    }
    uint32_t bus_hz = printcart_player_bus_hz(&s_cfg);
    if (err == ESP_OK && s_cfg.output != PRINTCART_OUT_SIM) {
        err = set_run_clock(&bus_hz);
        if (err == ESP_OK && s_cfg.output == PRINTCART_OUT_LIVE) {
            err = check_clock();
        }
    }
    if (err == ESP_OK) {
        s_col_words = PRINTCART_WAVEFORM_WORDS(s_run_tpl_len);
        s_col_us = printcart_column_us(s_run_tpl_len, bus_hz);
        uint64_t min_q16 = (uint64_t)printcart_min_period_us(s_run_tpl_len, bus_hz) * TICKS_PER_US << 16;
        uint64_t max_q16 = (uint64_t)MAX_PERIOD_US * TICKS_PER_US << 16;
        const uint64_t warm_min_q16 =
            warm_columns ? (uint64_t)printcart_min_period_us(s_warm_tpl_len, bus_hz) * TICKS_PER_US << 16 : 0;
        if (timing != PRINTCART_TIMING_EXT_CLOCK && s_cfg.output != PRINTCART_OUT_SIM && period_q16 < min_q16) {
            err = ESP_ERR_INVALID_ARG;
            ESP_LOGE(TAG, "period must be at least %lu us (one column takes %lu us)",
                     (unsigned long)(s_col_us + PRINTCART_PERIOD_MARGIN_US), (unsigned long)s_col_us);
        } else if (warm_columns && s_cfg.output != PRINTCART_OUT_SIM && warm_q16 < warm_min_q16) {
            err = ESP_ERR_INVALID_ARG;
            ESP_LOGE(TAG, "warm-up period must be at least %lu us",
                     (unsigned long)printcart_min_period_us(s_warm_tpl_len, bus_hz));
        } else if (timing != PRINTCART_TIMING_EXT_CLOCK && period_q16 > max_q16) {
            err = ESP_ERR_INVALID_ARG;
            ESP_LOGE(TAG, "period must be at most %lu us", (unsigned long)MAX_PERIOD_US);
        }
    }
    if (err != ESP_OK) {
        xSemaphoreGive(s_idle_sem);
        return err;
    }

    for (int i = 0; i < PRINTCART_BUS_SLOTS; i++) {
        s_slot[i] = SLOT_FREE;
    }
    s_send_idx = 0;
    s_fill_idx = 0;
    s_sent = s_underruns = s_overruns = s_checks_failed = s_late_max = 0;
    s_clock_outliers = s_clock_worst_dev = s_clock_worst_ticks = s_clock_worst_words = 0;
    s_clock_run = 0;
    s_consecutive_overruns = 0;
    s_slipped = false;
    s_slip_cause = PRINTCART_FAULT_NONE;
    s_fault = NULL;
    s_fault_code = PRINTCART_FAULT_NONE;
    s_fill_max = 0;
    s_stop_req = false;
    s_source_done = false;
    s_waiting_trigger = false;
    s_source = source;
    s_source_ctx = ctx;
    s_timing = timing;
    s_period_q16 = period_q16;
    s_start_clock = start_clock;
    // Only a pass has a position to keep: a column more than a quarter period late stops it. A spit (scheduled for its
    // start only) and the test modes just record the lateness.
    s_keep_position = timing == PRINTCART_TIMING_SCHEDULED && !spit;
    s_late_limit = s_keep_position ? (uint32_t)(period_q16 >> 18) : UINT32_MAX;
    s_warm_fill_left = warm_columns;
    s_warm_send_left = warm_columns;
    s_warm_total = warm_columns;
    s_warm_period_q16 = warm_q16;
    s_run_live = s_cfg.output == PRINTCART_OUT_LIVE;
    s_run_output = s_cfg.output;
    s_running = true;
    xSemaphoreGive(s_start_sem);
    return ESP_OK;
}

static esp_err_t start_run(printcart_column_source_t source, void *ctx, printcart_timing_t timing,
                           uint64_t period_q16, uint64_t start_clock, const printcart_spit_opts_t *spit)
{
    ctl_lock();
    esp_err_t err = start_run_locked(source, ctx, timing, period_q16, start_clock, spit);
    ctl_unlock();
    return err;
}

esp_err_t printcart_player_start(printcart_column_source_t source, void *ctx, printcart_timing_t timing,
                                 uint32_t period_us)
{
    ESP_RETURN_ON_FALSE(timing != PRINTCART_TIMING_SCHEDULED, ESP_ERR_INVALID_ARG, TAG,
                        "use printcart_player_start_at() for scheduled runs");
    return start_run(source, ctx, timing, (uint64_t)period_us * TICKS_PER_US << 16, 0, NULL);
}

esp_err_t printcart_player_start_at(printcart_column_source_t source, void *ctx, uint64_t start,
                                    uint32_t period_ticks, uint16_t period_frac)
{
    return start_run(source, ctx, PRINTCART_TIMING_SCHEDULED, ((uint64_t)period_ticks << 16) | period_frac, start,
                     NULL);
}

esp_err_t printcart_player_start_spit(printcart_column_source_t source, void *ctx, uint64_t start,
                                      uint32_t period_ticks, const printcart_spit_opts_t *opts)
{
    ESP_RETURN_ON_FALSE(opts, ESP_ERR_INVALID_ARG, TAG, "no spit options");
    ESP_RETURN_ON_FALSE(!opts->warm_columns || (opts->warm_words >= 1 && opts->warm_words <= PRINTCART_WARM_MAX_WORDS),
                        ESP_ERR_INVALID_ARG, TAG, "warm-up pulse must be 1..%d words", PRINTCART_WARM_MAX_WORDS);
    return start_run(source, ctx, PRINTCART_TIMING_SCHEDULED, (uint64_t)period_ticks << 16, start, opts);
}

void printcart_player_stop(void)
{
    if (!printcart_player_ready()) {
        return;
    }
    if (s_running) {
        s_stop_req = true;
        alarm_stop();
        xTaskNotifyGive(s_task);
        printcart_player_wait(2000);
    }
    printcart_bus_detach();
}

esp_err_t printcart_player_reserve(void)
{
    if (!printcart_player_ready()) {
        return ESP_ERR_INVALID_STATE;
    }
    ctl_lock();
    // Holding the idle semaphore makes start_run_locked() refuse, as it does while a run is active.
    esp_err_t err = !s_reserved && xSemaphoreTake(s_idle_sem, 0) == pdTRUE ? ESP_OK : ESP_ERR_INVALID_STATE;
    if (err == ESP_OK) {
        s_reserved = true;
    }
    ctl_unlock();
    return err;
}

void printcart_player_release(void)
{
    ctl_lock();
    if (s_reserved) {
        s_reserved = false;
        xSemaphoreGive(s_idle_sem);
    }
    ctl_unlock();
}

bool printcart_player_wait(uint32_t timeout_ms)
{
    if (!printcart_player_ready()) {
        return true;
    }
    if (xSemaphoreTake(s_idle_sem, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return false;
    }
    xSemaphoreGive(s_idle_sem);
    return true;
}

void printcart_player_get_status(printcart_player_status_t *st)
{
    bool armed = armed_now();
    int64_t left = armed ? (s_armed_until - esp_timer_get_time()) / 1000000 : 0;
    if (armed && s_armed_until == INT64_MAX) {
        left = UINT32_MAX;  // armed by the Klipper link until disabled
    }
    const uint32_t sent = s_sent;  // read once: the DMA completion ISR advances it
    *st = (printcart_player_status_t){
        .running = s_running,
        .waiting_for_trigger = s_waiting_trigger,
        .columns_sent = sent,
        .underruns = s_underruns,
        .overruns = s_overruns,
        .checks_failed = s_checks_failed,
        .last_fault = s_fault,
        .fault = s_fault ? s_fault_code : PRINTCART_FAULT_NONE,
        .warm_left = s_warm_total > sent ? s_warm_total - sent : 0,
        .fill_max_ticks = s_fill_max,
        .column_words = PRINTCART_WAVEFORM_WORDS(s_tpl_len),
        .column_us = s_col_us,
        .bus_hz = printcart_bus_get_clock(),
        .measured_hz = printcart_bus_measured_hz(),
        .armed = armed,
        .armed_left_s = (uint32_t)(left > 0 ? (left > UINT32_MAX ? UINT32_MAX : left) : 0),
        .late_max_ticks = s_late_max,
        .clock_outliers = s_clock_outliers,
        .clock_probes = s_clock_probes,
        .clock_resets = s_clock_resets,
        .clock_refused = s_clock_refused,
        .clock_probe_hz = s_clock_probe_hz,
    };
}

static bool s_ready;

bool printcart_player_ready(void)
{
    return s_ready;
}

esp_err_t printcart_player_init(void)
{
    ESP_RETURN_ON_ERROR(rebuild_template(&s_cfg, s_tpl, &s_tpl_len), TAG, "template");
    ESP_RETURN_ON_ERROR(printcart_bus_init(on_bus_done, NULL), TAG, "bus");
    ESP_RETURN_ON_ERROR(pdclock_init(), TAG, "clock");
    ESP_RETURN_ON_ERROR(pdclock_set_alarm_callback(on_alarm, NULL), TAG, "clock alarm");

    s_start_sem = xSemaphoreCreateBinary();
    s_idle_sem = xSemaphoreCreateBinary();
    s_ctl_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_start_sem && s_idle_sem && s_ctl_lock, ESP_ERR_NO_MEM, TAG, "semaphores");
    xSemaphoreGive(s_idle_sem);
    ESP_RETURN_ON_FALSE(xTaskCreatePinnedToCore(run_task, "cart", 4096, NULL, 20, &s_task, 1) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "task");
    s_ready = true;
    return ESP_OK;
}
