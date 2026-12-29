/**
 * @file furi_hal_subghz.c
 * CC1101 with the antenna switch of the board
 *
 * The counterpart of targets/f7/furi_hal/furi_hal_subghz.c. In asynchronous mode the CC1101
 * is only the radio, its GDO0 pin is the demodulated or modulating signal:
 *
 *  - Reception: MCPWM capture. It has a time stamp for each edge like the timer of the STM32,
 *    and no limit on the length of a pulse. The receiver of the RMT would stop at 32 ms.
 *  - Transmission: RMT, refilled from its interrupt.
 */
#include <furi_hal_subghz.h>
#include <furi_hal_subghz_i.h>
#include <furi_hal_subghz_tembed.h>

#include <furi_hal_cortex.h>
#include <furi_hal_region.h>
#include <furi_hal_region_i.h>
#include <furi_hal_interrupt.h>
#include <furi_hal_resources.h>
#include <furi_hal_rtc.h>
#include <furi_hal_speaker_tembed.h>
#include <furi_hal_spi.h>
#include <board_pins.h>
#include <furi.h>

#include <cc1101.h>

#include <driver/mcpwm_cap.h>
#include <driver/rmt_tx.h>
#include <esp_rom_gpio.h>
#include <sdkconfig.h>
#include <soc/gpio_sig_map.h>

#define TAG "FuriHalSubGhz"

#define SUBGHZ_BUS (&furi_hal_spi_bus_handle_subghz)

#define SUBGHZ_STATE_TIMEOUT_US (10000)

#define SUBGHZ_TX_RESOLUTION_HZ (1000 * 1000)
/* The RMT has 192 symbols for all transmitters. An interrupt refills half of these, that is
 * 48 pulses. Even at 25 us per pulse there is more than a millisecond for it. */
#define SUBGHZ_TX_SYMBOLS       (96)
/* 15 bits, longer pulses are split */
#define SUBGHZ_TX_DURATION_MAX  (0x7FFFu)

typedef enum {
    SubGhzStateInit,
    SubGhzStateBroken,
    SubGhzStateIdle,
    SubGhzStateAsyncRx,
    SubGhzStateAsyncTx,
} SubGhzState;

typedef struct {
    volatile SubGhzState state;
    bool tx_allowed; /**< at the current frequency */
    bool extended_range;
    int32_t rolling_counter_mult;
    volatile bool loopback;
} FuriHalSubGhz;

typedef struct {
    mcpwm_cap_timer_handle_t timer;
    mcpwm_cap_channel_handle_t channel;
    FuriHalSubGhzCaptureCallback callback;
    void* context;
    uint32_t ticks_per_us;
    uint32_t last_ticks;
    bool level; /**< since last_ticks */
    bool synced;
    volatile uint32_t missed;
} FuriHalSubGhzAsyncRx;

typedef struct {
    rmt_channel_handle_t channel;
    rmt_encoder_handle_t encoder;
    FuriHalSubGhzAsyncTxCallback callback;
    void* context;
    uint32_t remaining; /**< of the current pulse, in us */
    bool level;
    bool finished;
    uint32_t duration[2]; /**< total, low and high */
    volatile bool complete;
} FuriHalSubGhzAsyncTx;

static FuriHalSubGhz furi_hal_subghz = {
    .state = SubGhzStateInit,
    .rolling_counter_mult = 1,
#ifdef CONFIG_TEMBED_UNIT_TESTS
    /* They transmit at 433.92 MHz */
    .loopback = true,
#endif
};
static FuriHalSubGhzAsyncRx furi_hal_subghz_rx_state;
static FuriHalSubGhzAsyncTx furi_hal_subghz_tx_state;

static const GpioPin gpio_rf_sw_0 = {.pin = BOARD_PIN_CC1101_SW0};
static const GpioPin gpio_rf_sw_1 = {.pin = BOARD_PIN_CC1101_SW1};

/* Settings */

int32_t furi_hal_subghz_get_rolling_counter_mult(void) {
    return furi_hal_subghz.rolling_counter_mult;
}

void furi_hal_subghz_set_rolling_counter_mult(int32_t mult) {
    furi_hal_subghz.rolling_counter_mult = mult;
}

void furi_hal_subghz_set_extended_range(bool enabled) {
    furi_hal_subghz.extended_range = enabled;
}

bool furi_hal_subghz_get_extended_range(void) {
    return furi_hal_subghz.extended_range;
}

/* The port has no way around the region rules */

void furi_hal_subghz_set_bypass_region(bool enabled) {
    if(enabled) FURI_LOG_W(TAG, "The region cannot be bypassed");
}

bool furi_hal_subghz_get_bypass_region(void) {
    return false;
}

void furi_hal_subghz_set_async_mirror_pin(const GpioPin* pin) {
    /* There is no free pin the signal could be copied to, only the way to the speaker */
    if(pin == &gpio_speaker) {
        furi_hal_speaker_signal_start();
    } else {
        furi_hal_speaker_signal_stop();
    }
}

const GpioPin* furi_hal_subghz_get_data_gpio(void) {
    return &gpio_cc1101_g0;
}

void furi_hal_subghz_set_loopback(bool enabled) {
    furi_check(furi_hal_subghz.state == SubGhzStateIdle);
    furi_hal_subghz.loopback = enabled;
}

uint32_t furi_hal_subghz_get_missed_edges(void) {
    return furi_hal_subghz_rx_state.missed;
}

/* Radio */

static void furi_hal_subghz_data_pin_release(void) {
    /* The RMT stays connected to the pin otherwise */
    esp_rom_gpio_connect_out_signal(BOARD_PIN_CC1101_GDO0, SIG_GPIO_OUT_IDX, false, false);
    furi_hal_gpio_init(&gpio_cc1101_g0, GpioModeAnalog, GpioPullNo, GpioSpeedLow);
}

static bool furi_hal_subghz_wait_data_pin(bool level) {
    FuriHalCortexTimer timeout = furi_hal_cortex_timer_get(SUBGHZ_STATE_TIMEOUT_US);
    while(furi_hal_gpio_read(&gpio_cc1101_g0) != level) {
        if(furi_hal_cortex_timer_is_expired(timeout)) return false;
    }
    return true;
}

void furi_hal_subghz_init(void) {
    furi_check(furi_hal_subghz.state == SubGhzStateInit);
    furi_hal_subghz.state = SubGhzStateBroken;

    furi_hal_gpio_init_simple(&gpio_rf_sw_0, GpioModeOutputPushPull);
    furi_hal_gpio_init_simple(&gpio_rf_sw_1, GpioModeOutputPushPull);
    furi_hal_subghz_set_path(FuriHalSubGhzPathIsolate);

    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_reset(SUBGHZ_BUS);
    cc1101_write_reg(SUBGHZ_BUS, CC1101_IOCFG0, CC1101IocfgHighImpedance);
    furi_hal_gpio_init(&gpio_cc1101_g0, GpioModeInput, GpioPullNo, GpioSpeedLow);

    /* Self test: the chip has to drive its data pin to both levels */
    cc1101_write_reg(SUBGHZ_BUS, CC1101_IOCFG0, CC1101IocfgHW);
    bool ok = furi_hal_subghz_wait_data_pin(false);
    cc1101_write_reg(SUBGHZ_BUS, CC1101_IOCFG0, CC1101IocfgHW | CC1101_IOCFG_INV);
    ok = furi_hal_subghz_wait_data_pin(true) && ok;

    cc1101_write_reg(SUBGHZ_BUS, CC1101_IOCFG0, CC1101IocfgHighImpedance);
    furi_hal_subghz_data_pin_release();
    cc1101_shutdown(SUBGHZ_BUS);
    furi_hal_spi_release(SUBGHZ_BUS);

    if(ok) {
        furi_hal_subghz.state = SubGhzStateIdle;
        FURI_LOG_I(TAG, "Init OK");
    } else {
        FURI_LOG_E(TAG, "Init Fail");
    }
}

void furi_hal_subghz_sleep(void) {
    furi_check(furi_hal_subghz.state == SubGhzStateIdle);

    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_switch_to_idle(SUBGHZ_BUS);
    cc1101_write_reg(SUBGHZ_BUS, CC1101_IOCFG0, CC1101IocfgHighImpedance);
    furi_hal_subghz_data_pin_release();
    cc1101_shutdown(SUBGHZ_BUS);
    furi_hal_spi_release(SUBGHZ_BUS);
}

void furi_hal_subghz_dump_state(void) {
    furi_hal_spi_acquire(SUBGHZ_BUS);
    printf(
        "[furi_hal_subghz] cc1101 chip %d, version %d\r\n",
        cc1101_get_partnumber(SUBGHZ_BUS),
        cc1101_get_version(SUBGHZ_BUS));
    furi_hal_spi_release(SUBGHZ_BUS);
}

/** Write pairs of register and value until register 0
 * @return the number of bytes before the end mark
 */
static size_t furi_hal_subghz_write_registers(const uint8_t* data) {
    furi_hal_subghz_reset();
    furi_hal_spi_acquire(SUBGHZ_BUS);
    size_t i = 0;
    for(; data[i]; i += 2) {
        cc1101_write_reg(SUBGHZ_BUS, data[i], data[i + 1]);
    }
    furi_hal_spi_release(SUBGHZ_BUS);
    return i;
}

void furi_hal_subghz_load_custom_preset(const uint8_t* preset_data) {
    furi_check(preset_data);

    const size_t size = furi_hal_subghz_write_registers(preset_data);
    const uint8_t* patable = &preset_data[size + 2];
    furi_hal_subghz_load_patable(patable);

    if(furi_hal_rtc_is_flag_set(FuriHalRtcFlagDebug)) {
        FURI_LOG_D(TAG, "Loading custom preset");
        for(size_t i = 0; i < size; i += 2) {
            FURI_LOG_D(TAG, "Reg[%zu]: %02X=%02X", i, preset_data[i], preset_data[i + 1]);
        }
        for(size_t i = 0; i < 8; i++) {
            FURI_LOG_D(TAG, "PA[%zu]:  %02X", i, patable[i]);
        }
    }
}

void furi_hal_subghz_load_registers(const uint8_t* data) {
    furi_check(data);
    furi_hal_subghz_write_registers(data);
}

void furi_hal_subghz_load_patable(const uint8_t data[8]) {
    furi_check(data);
    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_set_pa_table(SUBGHZ_BUS, data);
    furi_hal_spi_release(SUBGHZ_BUS);
}

void furi_hal_subghz_write_packet(const uint8_t* data, uint8_t size) {
    furi_check(data);
    furi_check(size);
    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_flush_tx(SUBGHZ_BUS);
    cc1101_write_reg(SUBGHZ_BUS, CC1101_FIFO, size);
    cc1101_write_fifo(SUBGHZ_BUS, data, size);
    furi_hal_spi_release(SUBGHZ_BUS);
}

void furi_hal_subghz_flush_rx(void) {
    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_flush_rx(SUBGHZ_BUS);
    furi_hal_spi_release(SUBGHZ_BUS);
}

void furi_hal_subghz_flush_tx(void) {
    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_flush_tx(SUBGHZ_BUS);
    furi_hal_spi_release(SUBGHZ_BUS);
}

static uint8_t furi_hal_subghz_read_status(uint8_t reg) {
    uint8_t value = 0;
    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_read_reg(SUBGHZ_BUS, reg | CC1101_BURST, &value);
    furi_hal_spi_release(SUBGHZ_BUS);
    return value;
}

bool furi_hal_subghz_rx_pipe_not_empty(void) {
    /* Bit 7 is the overflow */
    return furi_hal_subghz_read_status(CC1101_STATUS_RXBYTES) & 0x7F;
}

bool furi_hal_subghz_is_rx_data_crc_valid(void) {
    return furi_hal_subghz_read_status(CC1101_STATUS_LQI) & 0x80;
}

uint8_t furi_hal_subghz_get_lqi(void) {
    return furi_hal_subghz_read_status(CC1101_STATUS_LQI) & 0x7F;
}

float furi_hal_subghz_get_rssi(void) {
    /* Half dB steps, two's complement */
    const int8_t value = (int8_t)furi_hal_subghz_read_status(CC1101_STATUS_RSSI);
    return value / 2.0f - 74.0f;
}

void furi_hal_subghz_read_packet(uint8_t* data, uint8_t* size) {
    furi_check(data);
    furi_check(size);
    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_read_fifo(SUBGHZ_BUS, data, size);
    furi_hal_spi_release(SUBGHZ_BUS);
}

void furi_hal_subghz_shutdown(void) {
    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_shutdown(SUBGHZ_BUS);
    furi_hal_spi_release(SUBGHZ_BUS);
}

void furi_hal_subghz_reset(void) {
    furi_hal_spi_acquire(SUBGHZ_BUS);
    furi_hal_subghz_data_pin_release();
    cc1101_switch_to_idle(SUBGHZ_BUS);
    cc1101_reset(SUBGHZ_BUS);
    /* After a reset the chip puts its clock on the pin */
    cc1101_write_reg(SUBGHZ_BUS, CC1101_IOCFG0, CC1101IocfgHighImpedance);
    furi_hal_spi_release(SUBGHZ_BUS);
}

void furi_hal_subghz_idle(void) {
    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_switch_to_idle(SUBGHZ_BUS);
    furi_check(cc1101_wait_status_state(SUBGHZ_BUS, CC1101StateIDLE, SUBGHZ_STATE_TIMEOUT_US));
    furi_hal_spi_release(SUBGHZ_BUS);
}

void furi_hal_subghz_rx(void) {
    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_switch_to_rx(SUBGHZ_BUS);
    furi_check(cc1101_wait_status_state(SUBGHZ_BUS, CC1101StateRX, SUBGHZ_STATE_TIMEOUT_US));
    furi_hal_spi_release(SUBGHZ_BUS);
}

bool furi_hal_subghz_tx(void) {
    if(!furi_hal_subghz.tx_allowed || furi_hal_subghz.loopback) return false;
    furi_hal_spi_acquire(SUBGHZ_BUS);
    cc1101_switch_to_tx(SUBGHZ_BUS);
    furi_check(cc1101_wait_status_state(SUBGHZ_BUS, CC1101StateTX, SUBGHZ_STATE_TIMEOUT_US));
    furi_hal_spi_release(SUBGHZ_BUS);
    return true;
}

/* Frequency */

bool furi_hal_subghz_is_frequency_valid(uint32_t value) {
    /* Same as on the Flipper, wider than the data sheet */
    return (value >= 281000000 && value <= 361000000) ||
           (value >= 378000000 && value <= 481000000) ||
           (value >= 749000000 && value <= 962000000);
}

SubGhzTx furi_hal_subghz_check_tx(uint32_t value) {
    if(!furi_hal_subghz_is_frequency_valid(value)) {
        FURI_LOG_I(TAG, "Frequency blocked - outside supported range");
        return SubGhzTxUnsupported;
    }

    if(!furi_hal_subghz.extended_range && !(value >= 299999755 && value <= 350000335) &&
       !(value >= 386999938 && value <= 467750000) &&
       !(value >= 778999847 && value <= 928000000)) {
        FURI_LOG_I(TAG, "Frequency blocked - outside default range");
        return SubGhzTxBlockedDefault;
    }

    if(!furi_hal_region_is_provisioned()) {
        FURI_LOG_I(TAG, "Frequency blocked - region not provisioned");
        return SubGhzTxBlockedRegionNotProvisioned;
    }
    if(!_furi_hal_region_is_frequency_allowed(value)) {
        FURI_LOG_I(TAG, "Frequency blocked - outside region range");
        return SubGhzTxBlockedRegion;
    }

    return SubGhzTxAllowed;
}

bool furi_hal_subghz_is_tx_allowed(uint32_t value) {
    return furi_hal_subghz_check_tx(value) == SubGhzTxAllowed;
}

uint32_t furi_hal_subghz_set_frequency(uint32_t value) {
    furi_hal_subghz.tx_allowed = furi_hal_subghz_is_tx_allowed(value);

    furi_hal_spi_acquire(SUBGHZ_BUS);
    const uint32_t real_frequency = cc1101_set_frequency(SUBGHZ_BUS, value);
    cc1101_calibrate(SUBGHZ_BUS);
    furi_check(cc1101_wait_status_state(SUBGHZ_BUS, CC1101StateIDLE, SUBGHZ_STATE_TIMEOUT_US));
    furi_hal_spi_release(SUBGHZ_BUS);
    return real_frequency;
}

void furi_hal_subghz_set_path(FuriHalSubGhzPath path) {
    /* From the schematic of the radio module (XY24A2). Two SKY13373 switch between the three
     * filters within microseconds, 0/0 disconnects all of them. */
    static const struct {
        bool sw_1;
        bool sw_0;
    } levels[] = {
        [FuriHalSubGhzPathIsolate] = {0, 0},
        [FuriHalSubGhzPath433] = {1, 1},
        [FuriHalSubGhzPath315] = {1, 0},
        [FuriHalSubGhzPath868] = {0, 1},
    };
    furi_check(path < COUNT_OF(levels));
    furi_hal_gpio_write(&gpio_rf_sw_1, levels[path].sw_1);
    furi_hal_gpio_write(&gpio_rf_sw_0, levels[path].sw_0);
}

uint32_t furi_hal_subghz_set_frequency_and_path(uint32_t value) {
    furi_check(furi_hal_subghz_is_frequency_valid(value));

    /* The requested frequency decides, the real one may be a few hundred Hz lower */
    const uint32_t real_frequency = furi_hal_subghz_set_frequency(value);
    if(value <= 361000000) {
        furi_hal_subghz_set_path(FuriHalSubGhzPath315);
    } else if(value <= 481000000) {
        furi_hal_subghz_set_path(FuriHalSubGhzPath433);
    } else {
        furi_hal_subghz_set_path(FuriHalSubGhzPath868);
    }
    return real_frequency;
}

/* Asynchronous reception */

static bool furi_hal_subghz_capture_isr(
    mcpwm_cap_channel_handle_t channel,
    const mcpwm_capture_event_data_t* event,
    void* context) {
    UNUSED(channel);
    FuriHalSubGhzAsyncRx* rx = context;
    const bool level = event->cap_edge == MCPWM_CAP_EDGE_POS;

    if(!rx->synced) {
        rx->synced = true;
    } else if(level == rx->level) {
        /* There was an edge in between that the hardware could not keep, so this level was
         * interrupted for a few microseconds. Take it as one pulse. */
        rx->missed = rx->missed + 1;
        return false;
    } else {
        const uint32_t duration = (event->cap_value - rx->last_ticks) / rx->ticks_per_us;
        rx->callback(rx->level, duration, rx->context);
        furi_hal_speaker_signal_push(rx->level, duration);
    }
    rx->level = level;
    rx->last_ticks = event->cap_value;
    /* The callback uses Furi primitives, they switch threads on their own */
    return false;
}

void furi_hal_subghz_start_async_rx(FuriHalSubGhzCaptureCallback callback, void* context) {
    furi_check(furi_hal_subghz.state == SubGhzStateIdle);
    furi_check(callback);
    FuriHalSubGhzAsyncRx* rx = &furi_hal_subghz_rx_state;

    *rx = (FuriHalSubGhzAsyncRx){.callback = callback, .context = context};

    const mcpwm_capture_timer_config_t timer = {
        .group_id = 0,
        .clk_src = MCPWM_CAPTURE_CLK_SRC_DEFAULT,
    };
    furi_check(mcpwm_new_capture_timer(&timer, &rx->timer) == ESP_OK);
    uint32_t resolution;
    furi_check(mcpwm_capture_timer_get_resolution(rx->timer, &resolution) == ESP_OK);
    rx->ticks_per_us = resolution / 1000000;

    /* Nobody drives the pin before the start of a loopback transmission */
    furi_hal_gpio_init(
        &gpio_cc1101_g0,
        GpioModeInput,
        furi_hal_subghz.loopback ? GpioPullDown : GpioPullNo,
        GpioSpeedLow);
    const mcpwm_capture_channel_config_t channel = {
        .gpio_num = BOARD_PIN_CC1101_GDO0,
        /* The unit only holds one edge. Go before other interrupts, to be there for the next. */
        .intr_priority = FURI_HAL_INTERRUPT_PRIORITY_CAPTURE,
        .prescale = 1,
        .flags = {.pos_edge = true, .neg_edge = true},
    };
    furi_check(mcpwm_new_capture_channel(rx->timer, &channel, &rx->channel) == ESP_OK);
    const mcpwm_capture_event_callbacks_t callbacks = {.on_cap = furi_hal_subghz_capture_isr};
    furi_check(
        mcpwm_capture_channel_register_event_callbacks(rx->channel, &callbacks, rx) == ESP_OK);
    furi_check(mcpwm_capture_timer_enable(rx->timer) == ESP_OK);
    furi_check(mcpwm_capture_channel_enable(rx->channel) == ESP_OK);
    furi_check(mcpwm_capture_timer_start(rx->timer) == ESP_OK);

    /* In a loopback test the transmission starts later, on top of this */
    if(furi_hal_subghz.loopback) return;
    furi_hal_subghz.state = SubGhzStateAsyncRx;
    furi_hal_subghz_rx();
}

void furi_hal_subghz_stop_async_rx(void) {
    FuriHalSubGhzAsyncRx* rx = &furi_hal_subghz_rx_state;
    if(!furi_hal_subghz.loopback) {
        furi_check(furi_hal_subghz.state == SubGhzStateAsyncRx);
        furi_hal_subghz.state = SubGhzStateIdle;
        furi_hal_subghz_idle();
    }

    mcpwm_capture_timer_stop(rx->timer);
    furi_check(mcpwm_capture_channel_disable(rx->channel) == ESP_OK);
    furi_check(mcpwm_del_capture_channel(rx->channel) == ESP_OK);
    furi_check(mcpwm_capture_timer_disable(rx->timer) == ESP_OK);
    furi_check(mcpwm_del_capture_timer(rx->timer) == ESP_OK);

    furi_hal_subghz_data_pin_release();
}

/* Asynchronous transmission */

/** Next part of a pulse that fits into the RMT
 * @return its duration, 0 at the end of the transmission
 */
static uint32_t furi_hal_subghz_tx_next(FuriHalSubGhzAsyncTx* tx) {
    while(tx->remaining == 0) {
        if(tx->finished) return 0;
        const LevelDuration ld = tx->callback(tx->context);
        if(level_duration_is_reset(ld)) {
            tx->finished = true;
        } else if(level_duration_is_wait(ld)) {
            /* No data yet: transmit nothing, and ask again later */
            tx->level = false;
            tx->remaining = FURI_HAL_SUBGHZ_ASYNC_TX_GUARD_TIME;
        } else {
            tx->level = level_duration_get_level(ld);
            tx->remaining = level_duration_get_duration(ld);
        }
    }

    uint32_t duration = tx->remaining;
    if(duration > SUBGHZ_TX_DURATION_MAX) duration = SUBGHZ_TX_DURATION_MAX;
    tx->remaining -= duration;
    tx->duration[tx->level] += duration;
    furi_hal_speaker_signal_push(tx->level, duration);
    return duration;
}

/* Runs in the interrupt, except for the first call */
static size_t furi_hal_subghz_tx_encode(
    const void* data,
    size_t data_size,
    size_t symbols_written,
    size_t symbols_free,
    rmt_symbol_word_t* symbols,
    bool* done,
    void* context) {
    UNUSED(data);
    UNUSED(data_size);
    UNUSED(symbols_written);
    FuriHalSubGhzAsyncTx* tx = context;

    size_t count = 0;
    while(count < symbols_free) {
        rmt_symbol_word_t symbol = {};
        symbol.duration0 = furi_hal_subghz_tx_next(tx);
        if(symbol.duration0 == 0) {
            *done = true;
            break;
        }
        symbol.level0 = tx->level;
        symbol.duration1 = furi_hal_subghz_tx_next(tx);
        symbol.level1 = tx->level;
        if(symbol.duration1 == 0) {
            /* Zero is the end mark of the hardware, it belongs into a symbol of its own */
            symbol.duration1 = 1;
            symbol.level1 = 0;
        }
        /* The memory of the peripheral only takes whole words */
        symbols[count++].val = symbol.val;
    }
    return count;
}

static bool furi_hal_subghz_tx_done_isr(
    rmt_channel_handle_t channel,
    const rmt_tx_done_event_data_t* event,
    void* context) {
    UNUSED(channel);
    UNUSED(event);
    FuriHalSubGhzAsyncTx* tx = context;
    tx->complete = true;
    return false;
}

bool furi_hal_subghz_start_async_tx(FuriHalSubGhzAsyncTxCallback callback, void* context) {
    furi_check(furi_hal_subghz.state == SubGhzStateIdle);
    furi_check(callback);
    FuriHalSubGhzAsyncTx* tx = &furi_hal_subghz_tx_state;

    if(!furi_hal_subghz.loopback && !furi_hal_subghz.tx_allowed) return false;

    *tx = (FuriHalSubGhzAsyncTx){.callback = callback, .context = context};
    furi_hal_subghz.state = SubGhzStateAsyncTx;

    /* In TX state the data pin of the CC1101 is an input. Switch before the pin is driven
     * from this side, low is no carrier with OOK. */
    if(!furi_hal_subghz.loopback) {
        furi_hal_gpio_init(&gpio_cc1101_g0, GpioModeInput, GpioPullDown, GpioSpeedLow);
        furi_hal_subghz_tx();
    }

    const rmt_simple_encoder_config_t encoder = {
        .callback = furi_hal_subghz_tx_encode,
        .arg = tx,
        .min_chunk_size = 1,
    };
    furi_check(rmt_new_simple_encoder(&encoder, &tx->encoder) == ESP_OK);
    const rmt_tx_channel_config_t channel = {
        .gpio_num = BOARD_PIN_CC1101_GDO0,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = SUBGHZ_TX_RESOLUTION_HZ,
        .mem_block_symbols = SUBGHZ_TX_SYMBOLS,
        .trans_queue_depth = 1,
    };
    furi_check(rmt_new_tx_channel(&channel, &tx->channel) == ESP_OK);
    const rmt_tx_event_callbacks_t callbacks = {.on_trans_done = furi_hal_subghz_tx_done_isr};
    furi_check(rmt_tx_register_event_callbacks(tx->channel, &callbacks, tx) == ESP_OK);
    furi_check(rmt_enable(tx->channel) == ESP_OK);

    /* The data comes from the callback, but the driver insists on a buffer */
    static const uint8_t payload = 0;
    const rmt_transmit_config_t config = {.loop_count = 0, .flags = {.eot_level = 0}};
    furi_check(
        rmt_transmit(tx->channel, tx->encoder, &payload, sizeof(payload), &config) == ESP_OK);
    return true;
}

bool furi_hal_subghz_is_async_tx_complete(void) {
    return furi_hal_subghz.state == SubGhzStateAsyncTx && furi_hal_subghz_tx_state.complete;
}

void furi_hal_subghz_stop_async_tx(void) {
    furi_check(furi_hal_subghz.state == SubGhzStateAsyncTx);
    FuriHalSubGhzAsyncTx* tx = &furi_hal_subghz_tx_state;

    if(!furi_hal_subghz.loopback) furi_hal_subghz_idle();

    furi_check(rmt_disable(tx->channel) == ESP_OK);
    furi_check(rmt_del_channel(tx->channel) == ESP_OK);
    furi_check(rmt_del_encoder(tx->encoder) == ESP_OK);
    if(!furi_hal_subghz.loopback) furi_hal_subghz_data_pin_release();

    furi_hal_subghz.state = SubGhzStateIdle;

    const uint32_t total = tx->duration[0] + tx->duration[1];
    FURI_LOG_D(
        TAG,
        "Async TX: on %luus, off %luus, duty cycle %lu%%",
        tx->duration[1],
        tx->duration[0],
        total ? (uint32_t)(100ULL * tx->duration[1] / total) : 0);
}
