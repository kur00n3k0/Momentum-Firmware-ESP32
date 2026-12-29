/**
 * @file furi_hal_infrared.c
 * Infrared transmitter and receiver
 *
 * The counterpart of targets/f7/furi_hal/furi_hal_infrared.c:
 *
 *  - Reception: the receiver of the board removes the carrier, its output is low during a mark.
 *    MCPWM capture has a time stamp for each edge, a general purpose timer finds the silence
 *    after a signal.
 *  - Transmission: RMT, refilled from its interrupt. It also generates the carrier.
 */
#include <furi_hal_infrared.h>
#include <furi_hal_infrared_tembed.h>

#include <furi_hal_gpio.h>
#include <furi_hal_interrupt.h>
#include <furi_hal_resources.h>
#include <board_pins.h>
#include <furi.h>

#include <driver/gpio.h>
#include <driver/gptimer.h>
#include <driver/mcpwm_cap.h>
#include <driver/rmt_tx.h>

#define TAG "FuriHalInfrared"

/* The Sub-GHz receiver has the capture unit of the other one */
#define INFRARED_RX_MCPWM_GROUP (1)

#define INFRARED_TX_RESOLUTION_HZ (1000 * 1000)
/* The smallest amount. An interrupt refills half of these, which last for more than 10 ms. */
#define INFRARED_TX_SYMBOLS       (48)
/* 15 bits, longer pulses are split */
#define INFRARED_TX_DURATION_MAX  (0x7FFFu)

typedef struct {
    FuriHalInfraredRxCaptureCallback capture_callback;
    void* capture_context;
    FuriHalInfraredRxTimeoutCallback timeout_callback;
    void* timeout_context;

    volatile bool running;
    mcpwm_cap_timer_handle_t timer;
    mcpwm_cap_channel_handle_t channel;
    gptimer_handle_t silence_timer;
    uint32_t timeout; /**< in us, 0 is none */
    uint32_t ticks_per_us;
    uint32_t last_ticks;
    bool mark; /**< since last_ticks */
    volatile bool silence; /**< the timeout passed since the last mark */
    volatile uint32_t missed;
} FuriHalInfraredRx;

typedef struct {
    FuriHalInfraredTxGetDataISRCallback data_callback;
    void* data_context;
    FuriHalInfraredTxSignalSentISRCallback signal_sent_callback;
    void* signal_sent_context;

    volatile bool running;
    volatile bool stop;
    rmt_channel_handle_t channel;
    rmt_encoder_handle_t encoder;
    FuriSemaphore* done;

    uint32_t remaining; /**< of the current pulse, in us */
    bool level;
    FuriHalInfraredTxGetDataState status; /**< of the current pulse */
    bool finished;

    /* Ends of the packets in the memory of the RMT, counted in symbols. A packet has at least
     * one symbol, so there can not be more of them. */
    size_t packet_ends[INFRARED_TX_SYMBOLS + 1];
    size_t packet_first;
    size_t packet_count;
} FuriHalInfraredTx;

static FuriHalInfraredRx furi_hal_infrared_rx;
static FuriHalInfraredTx furi_hal_infrared_tx;
static volatile bool furi_hal_infrared_loopback;

void furi_hal_infrared_set_loopback(bool enabled) {
    furi_check(!furi_hal_infrared_rx.running && !furi_hal_infrared_tx.running);
    furi_hal_infrared_loopback = enabled;
}

uint32_t furi_hal_infrared_get_missed_edges(void) {
    return furi_hal_infrared_rx.missed;
}

bool furi_hal_infrared_is_busy(void) {
    if(furi_hal_infrared_tx.running) return true;
    return furi_hal_infrared_rx.running && !furi_hal_infrared_loopback;
}

/* Reception */

static void furi_hal_infrared_silence_restart(FuriHalInfraredRx* rx) {
    if(rx->timeout == 0) return;
    /* The alarm works once, then it has to be set again */
    const gptimer_alarm_config_t alarm = {.alarm_count = rx->timeout};
    gptimer_set_raw_count(rx->silence_timer, 0);
    gptimer_set_alarm_action(rx->silence_timer, &alarm);
}

static bool furi_hal_infrared_silence_isr(
    gptimer_handle_t timer,
    const gptimer_alarm_event_data_t* event,
    void* context) {
    UNUSED(timer);
    UNUSED(event);
    FuriHalInfraredRx* rx = context;
    /* In the middle of a mark there is no silence, the timer starts again at its end */
    if(furi_hal_gpio_read(&gpio_infrared_rx)) {
        rx->silence = true;
        if(rx->timeout_callback) rx->timeout_callback(rx->timeout_context);
    }
    return false;
}

static bool furi_hal_infrared_capture_isr(
    mcpwm_cap_channel_handle_t channel,
    const mcpwm_capture_event_data_t* event,
    void* context) {
    UNUSED(channel);
    FuriHalInfraredRx* rx = context;
    const bool mark = event->cap_edge == MCPWM_CAP_EDGE_NEG;

    if(mark == rx->mark) {
        /* An edge in between came too fast. Take it as one pulse. */
        rx->missed = rx->missed + 1;
        return false;
    }

    uint32_t duration = (event->cap_value - rx->last_ticks) / rx->ticks_per_us;
    /* The time stamps repeat after less than a minute */
    if(rx->silence && duration < rx->timeout) duration = rx->timeout;
    if(duration == 0) duration = 1;

    rx->silence = false;
    rx->last_ticks = event->cap_value;
    rx->mark = mark;
    if(!mark) furi_hal_infrared_silence_restart(rx);

    if(rx->capture_callback) rx->capture_callback(rx->capture_context, !mark, duration);
    /* The callbacks use Furi primitives, they switch threads on their own */
    return false;
}

void furi_hal_infrared_async_rx_start(void) {
    FuriHalInfraredRx* rx = &furi_hal_infrared_rx;
    furi_check(!rx->running);
    furi_check(!furi_hal_infrared_tx.running || furi_hal_infrared_loopback);

    rx->running = true;
    rx->timeout = 0;
    rx->mark = false;
    /* The time before the first signal is unknown */
    rx->silence = true;
    rx->missed = 0;

    const gptimer_config_t silence_timer = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,
        /* Both change the state of the receiver, so one must not interrupt the other. They share
         * an interrupt: there are only two of this priority, and Bluetooth takes one. */
        .intr_priority = FURI_HAL_INTERRUPT_PRIORITY_CAPTURE,
        .flags = {.intr_shared = true},
    };
    furi_check(gptimer_new_timer(&silence_timer, &rx->silence_timer) == ESP_OK);
    const gptimer_event_callbacks_t silence_callbacks = {.on_alarm = furi_hal_infrared_silence_isr};
    furi_check(
        gptimer_register_event_callbacks(rx->silence_timer, &silence_callbacks, rx) == ESP_OK);
    furi_check(gptimer_enable(rx->silence_timer) == ESP_OK);
    furi_check(gptimer_start(rx->silence_timer) == ESP_OK);

    const mcpwm_capture_timer_config_t timer = {
        .group_id = INFRARED_RX_MCPWM_GROUP,
        .clk_src = MCPWM_CAPTURE_CLK_SRC_DEFAULT,
    };
    furi_check(mcpwm_new_capture_timer(&timer, &rx->timer) == ESP_OK);
    uint32_t resolution;
    furi_check(mcpwm_capture_timer_get_resolution(rx->timer, &resolution) == ESP_OK);
    rx->ticks_per_us = resolution / 1000000;

    furi_hal_gpio_init(&gpio_infrared_rx, GpioModeInput, GpioPullNo, GpioSpeedLow);
    const mcpwm_capture_channel_config_t channel = {
        .gpio_num = BOARD_PIN_IR_RX,
        /* The unit only holds one edge. Go before other interrupts, to be there for the next. */
        .intr_priority = FURI_HAL_INTERRUPT_PRIORITY_CAPTURE,
        .prescale = 1,
        .flags = {.pos_edge = true, .neg_edge = true},
    };
    furi_check(mcpwm_new_capture_channel(rx->timer, &channel, &rx->channel) == ESP_OK);
    const mcpwm_capture_event_callbacks_t callbacks = {.on_cap = furi_hal_infrared_capture_isr};
    furi_check(
        mcpwm_capture_channel_register_event_callbacks(rx->channel, &callbacks, rx) == ESP_OK);
    furi_check(mcpwm_capture_timer_enable(rx->timer) == ESP_OK);
    furi_check(mcpwm_capture_channel_enable(rx->channel) == ESP_OK);
    furi_check(mcpwm_capture_timer_start(rx->timer) == ESP_OK);
}

void furi_hal_infrared_async_rx_stop(void) {
    FuriHalInfraredRx* rx = &furi_hal_infrared_rx;
    furi_check(rx->running);

    mcpwm_capture_timer_stop(rx->timer);
    furi_check(mcpwm_capture_channel_disable(rx->channel) == ESP_OK);
    furi_check(mcpwm_del_capture_channel(rx->channel) == ESP_OK);
    furi_check(mcpwm_capture_timer_disable(rx->timer) == ESP_OK);
    furi_check(mcpwm_del_capture_timer(rx->timer) == ESP_OK);

    furi_check(gptimer_stop(rx->silence_timer) == ESP_OK);
    furi_check(gptimer_disable(rx->silence_timer) == ESP_OK);
    furi_check(gptimer_del_timer(rx->silence_timer) == ESP_OK);

    furi_hal_gpio_init(&gpio_infrared_rx, GpioModeInput, GpioPullNo, GpioSpeedLow);
    rx->running = false;
}

void furi_hal_infrared_async_rx_set_timeout(uint32_t timeout_us) {
    FuriHalInfraredRx* rx = &furi_hal_infrared_rx;
    furi_check(rx->running);

    FURI_CRITICAL_ENTER();
    rx->timeout = timeout_us;
    furi_hal_infrared_silence_restart(rx);
    FURI_CRITICAL_EXIT();
}

void furi_hal_infrared_async_rx_set_capture_isr_callback(
    FuriHalInfraredRxCaptureCallback callback,
    void* ctx) {
    FURI_CRITICAL_ENTER();
    furi_hal_infrared_rx.capture_callback = callback;
    furi_hal_infrared_rx.capture_context = ctx;
    FURI_CRITICAL_EXIT();
}

void furi_hal_infrared_async_rx_set_timeout_isr_callback(
    FuriHalInfraredRxTimeoutCallback callback,
    void* ctx) {
    FURI_CRITICAL_ENTER();
    furi_hal_infrared_rx.timeout_callback = callback;
    furi_hal_infrared_rx.timeout_context = ctx;
    FURI_CRITICAL_EXIT();
}

/* Transmission */

/** Next part of a pulse that fits into the RMT
 * @param      packet_end  set if this is the last part of a packet, not changed otherwise
 * @return     its duration, 0 at the end of the transmission
 */
static uint32_t furi_hal_infrared_tx_next(FuriHalInfraredTx* tx, bool* packet_end) {
    while(tx->remaining == 0) {
        if(tx->finished) return 0;
        tx->status = tx->data_callback(tx->data_context, &tx->remaining, &tx->level);
        if(tx->remaining == 0 && tx->status != FuriHalInfraredTxGetDataStateOk) {
            /* The packet ended with the pulse before this one */
            *packet_end = true;
            if(tx->status == FuriHalInfraredTxGetDataStateLastDone || tx->stop) {
                tx->finished = true;
            }
        }
    }

    const uint32_t duration = MIN(tx->remaining, INFRARED_TX_DURATION_MAX);
    tx->remaining -= duration;
    if(tx->remaining == 0 && tx->status != FuriHalInfraredTxGetDataStateOk) {
        *packet_end = true;
        if(tx->status == FuriHalInfraredTxGetDataStateLastDone || tx->stop) {
            tx->finished = true;
        }
    }
    return duration;
}

/** Report the packets that ended before this symbol */
static void furi_hal_infrared_tx_report(FuriHalInfraredTx* tx, size_t symbols_sent) {
    while(tx->packet_count && tx->packet_ends[tx->packet_first] <= symbols_sent) {
        tx->packet_first = (tx->packet_first + 1) % COUNT_OF(tx->packet_ends);
        tx->packet_count--;
        if(tx->signal_sent_callback) tx->signal_sent_callback(tx->signal_sent_context);
    }
}

/* Runs in the interrupt, except for the first call */
static size_t furi_hal_infrared_tx_encode(
    const void* data,
    size_t data_size,
    size_t symbols_written,
    size_t symbols_free,
    rmt_symbol_word_t* symbols,
    bool* done,
    void* context) {
    UNUSED(data);
    UNUSED(data_size);
    FuriHalInfraredTx* tx = context;

    /* The memory is full apart from the free part, everything before that is transmitted */
    if(symbols_written + symbols_free > INFRARED_TX_SYMBOLS) {
        furi_hal_infrared_tx_report(tx, symbols_written + symbols_free - INFRARED_TX_SYMBOLS);
    }

    size_t count = 0;
    while(count < symbols_free) {
        rmt_symbol_word_t symbol = {};
        bool packet_end = false;
        symbol.duration0 = furi_hal_infrared_tx_next(tx, &packet_end);
        if(symbol.duration0) {
            symbol.level0 = tx->level;
            symbol.duration1 = furi_hal_infrared_tx_next(tx, &packet_end);
            symbol.level1 = tx->level;
            if(symbol.duration1 == 0) {
                /* Zero is the end mark of the hardware, it belongs into a symbol of its own */
                symbol.duration1 = 1;
                symbol.level1 = 0;
            }
            /* The memory of the peripheral only takes whole words */
            symbols[count++].val = symbol.val;
        }
        if(packet_end && tx->packet_count < COUNT_OF(tx->packet_ends)) {
            const size_t last = (tx->packet_first + tx->packet_count) % COUNT_OF(tx->packet_ends);
            tx->packet_ends[last] = symbols_written + count;
            tx->packet_count++;
        }
        if(symbol.duration0 == 0) {
            *done = true;
            break;
        }
    }
    return count;
}

static bool furi_hal_infrared_tx_done_isr(
    rmt_channel_handle_t channel,
    const rmt_tx_done_event_data_t* event,
    void* context) {
    UNUSED(channel);
    UNUSED(event);
    FuriHalInfraredTx* tx = context;
    furi_hal_infrared_tx_report(tx, SIZE_MAX);
    furi_semaphore_release(tx->done);
    return false;
}

void furi_hal_infrared_async_tx_start(uint32_t freq, float duty_cycle) {
    FuriHalInfraredTx* tx = &furi_hal_infrared_tx;
    furi_check(duty_cycle > 0.0f && duty_cycle <= 1.0f);
    furi_check(freq >= INFRARED_MIN_FREQUENCY && freq <= INFRARED_MAX_FREQUENCY);
    furi_check(tx->data_callback);
    furi_check(!tx->running);
    furi_check(!furi_hal_infrared_rx.running || furi_hal_infrared_loopback);

    tx->running = true;
    tx->stop = false;
    tx->done = furi_semaphore_alloc(1, 0);
    tx->remaining = 0;
    tx->finished = false;
    tx->packet_first = 0;
    tx->packet_count = 0;

    const rmt_simple_encoder_config_t encoder = {
        .callback = furi_hal_infrared_tx_encode,
        .arg = tx,
        .min_chunk_size = 1,
    };
    furi_check(rmt_new_simple_encoder(&encoder, &tx->encoder) == ESP_OK);
    const rmt_tx_channel_config_t channel = {
        .gpio_num = BOARD_PIN_IR_TX,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = INFRARED_TX_RESOLUTION_HZ,
        .mem_block_symbols = INFRARED_TX_SYMBOLS,
        .trans_queue_depth = 1,
    };
    furi_check(rmt_new_tx_channel(&channel, &tx->channel) == ESP_OK);
    /* The test looks at the carrier */
    if(furi_hal_infrared_loopback) gpio_input_enable(BOARD_PIN_IR_TX);
    if(duty_cycle < 1.0f) {
        const rmt_carrier_config_t carrier = {
            .frequency_hz = freq,
            .duty_cycle = duty_cycle,
        };
        furi_check(rmt_apply_carrier(tx->channel, &carrier) == ESP_OK);
    }
    const rmt_tx_event_callbacks_t callbacks = {.on_trans_done = furi_hal_infrared_tx_done_isr};
    furi_check(rmt_tx_register_event_callbacks(tx->channel, &callbacks, tx) == ESP_OK);
    furi_check(rmt_enable(tx->channel) == ESP_OK);

    /* The data comes from the callback, but the driver insists on a buffer */
    static const uint8_t payload = 0;
    const rmt_transmit_config_t config = {.loop_count = 0, .flags = {.eot_level = 0}};
    furi_check(
        rmt_transmit(tx->channel, tx->encoder, &payload, sizeof(payload), &config) == ESP_OK);
}

void furi_hal_infrared_async_tx_wait_termination(void) {
    FuriHalInfraredTx* tx = &furi_hal_infrared_tx;
    furi_check(tx->running);

    furi_check(furi_semaphore_acquire(tx->done, FuriWaitForever) == FuriStatusOk);

    furi_check(rmt_disable(tx->channel) == ESP_OK);
    furi_check(rmt_del_channel(tx->channel) == ESP_OK);
    furi_check(rmt_del_encoder(tx->encoder) == ESP_OK);
    furi_semaphore_free(tx->done);

    /* The driver leaves the pin with a pull-up, that is some light */
    furi_hal_gpio_write(&gpio_infrared_tx, false);
    furi_hal_gpio_init(&gpio_infrared_tx, GpioModeOutputPushPull, GpioPullNo, GpioSpeedLow);
    tx->running = false;
}

void furi_hal_infrared_async_tx_stop(void) {
    furi_check(furi_hal_infrared_tx.running);
    /* The current packet is still completed */
    furi_hal_infrared_tx.stop = true;
    furi_hal_infrared_async_tx_wait_termination();
}

void furi_hal_infrared_async_tx_set_data_isr_callback(
    FuriHalInfraredTxGetDataISRCallback callback,
    void* context) {
    furi_check(!furi_hal_infrared_tx.running);
    furi_hal_infrared_tx.data_callback = callback;
    furi_hal_infrared_tx.data_context = context;
}

void furi_hal_infrared_async_tx_set_signal_sent_isr_callback(
    FuriHalInfraredTxSignalSentISRCallback callback,
    void* context) {
    furi_check(!furi_hal_infrared_tx.running);
    furi_hal_infrared_tx.signal_sent_callback = callback;
    furi_hal_infrared_tx.signal_sent_context = context;
}

/* The board has one transmitter, and no pin PA7 for an external one */

FuriHalInfraredTxPin furi_hal_infrared_detect_tx_output(void) {
    return FuriHalInfraredTxPinInternal;
}

void furi_hal_infrared_set_tx_output(FuriHalInfraredTxPin tx_pin) {
    furi_check(!furi_hal_infrared_tx.running);
    if(tx_pin != FuriHalInfraredTxPinInternal) {
        FURI_LOG_W(TAG, "No external transmitter, using the internal one");
    }
}
