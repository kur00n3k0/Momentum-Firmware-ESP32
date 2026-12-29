/**
 * Transmitter and receiver of the radio, connected through the data pin of the sleeping CC1101
 *
 * Nothing is radiated. This covers everything in the signal path but the radio itself: the
 * encoder, the RMT, the capture unit and the decoders.
 */
#include <applications/debug/unit_tests/tests/test.h>

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_subghz_tembed.h>

#include <lib/subghz/protocols/protocol_items.h>
#include <lib/subghz/receiver.h>
#include <lib/subghz/subghz_file_encoder_worker.h>

#include <gui/gui.h>
#include <storage/storage.h>

#include <board_pins.h>
#include <driver/rmt_tx.h>

#define TAG "TestLoopback"

#define UNIT_TESTS_PATH(name) EXT_PATH("unit_tests/subghz/" name)

/* In microseconds */
#define TOLERANCE (3)
#define TIMEOUT   (20000)

typedef struct {
    const uint32_t* durations; /**< high, low, high, ... */
    size_t count;
    size_t position;
} TestPattern;

typedef struct {
    LevelDuration* pulses;
    size_t size;
    volatile size_t count;
} TestRecord;

static LevelDuration test_pattern_yield(void* context) {
    TestPattern* pattern = context;
    if(pattern->position == pattern->count) return level_duration_reset();
    const size_t i = pattern->position++;
    return level_duration_make(i % 2 == 0, pattern->durations[i]);
}

static void test_record_callback(bool level, uint32_t duration, void* context) {
    TestRecord* record = context;
    if(record->count < record->size) {
        record->pulses[record->count] = level_duration_make(level, duration);
    }
    record->count = record->count + 1;
}

static bool test_wait_for_tx(void) {
    const uint32_t start = furi_get_tick();
    while(!furi_hal_subghz_is_async_tx_complete()) {
        if(furi_get_tick() - start > TIMEOUT) return false;
        furi_delay_ms(1);
    }
    return true;
}

/** Send a pattern that ends with a short high pulse, and compare what comes back */
static bool test_pattern(const uint32_t* durations, size_t count) {
    TestPattern pattern = {.durations = durations, .count = count};
    TestRecord record = {
        .pulses = malloc(count * sizeof(LevelDuration)),
        .size = count,
    };

    furi_hal_subghz_set_loopback(true);
    furi_hal_subghz_start_async_rx(test_record_callback, &record);
    furi_hal_subghz_start_async_tx(test_pattern_yield, &pattern);
    bool success = test_wait_for_tx();
    furi_delay_ms(2);
    furi_hal_subghz_stop_async_tx();
    furi_hal_subghz_stop_async_rx();

    if(record.count != count || furi_hal_subghz_get_missed_edges()) {
        printf(
            "%zu of %zu pulses, %lu edges missed\r\n",
            record.count,
            count,
            furi_hal_subghz_get_missed_edges());
        success = false;
    }
    int32_t worst = 0;
    for(size_t i = 0; success && i < count; i++) {
        const int32_t error =
            (int32_t)level_duration_get_duration(record.pulses[i]) - (int32_t)durations[i];
        if(ABS(error) > ABS(worst)) worst = error;
        if(level_duration_get_level(record.pulses[i]) != (i % 2 == 0) || ABS(error) > TOLERANCE) {
            printf("Pulse %zu: %lu us, error %ld us\r\n", i, durations[i], error);
            success = false;
        }
    }
    FURI_LOG_I(TAG, "%zu pulses, largest error %ld us", count, worst);
    free(record.pulses);
    return success;
}

MU_TEST(test_pulse_lengths) {
    /* Longer than the 32767 us of the RMT, and longer than several of them */
    static const uint32_t durations[] = {
        100,   100, 1,    100,   10,    20,    30,    40,     50,    100, 200,    400,
        12000, 350, 5000, 32766, 32767, 32768, 65534, 65535, 70000, 200, 150000, 50};
    /* Single microseconds are at the limit of the receiver */
    uint32_t pattern[COUNT_OF(durations)];
    memcpy(pattern, durations, sizeof(pattern));
    pattern[2] = 10;
    mu_check(test_pattern(pattern, COUNT_OF(pattern) - 1));
}

MU_TEST(test_fast_signal) {
    /* Faster than remote controls, and enough to go through the RMT memory many times. Below
     * about 30 us the receiver loses an edge now and then. */
    const size_t count = 4001;
    uint32_t* durations = malloc(count * sizeof(uint32_t));
    for(size_t i = 0; i < count; i++) {
        durations[i] = 50 + (i * 7) % 60;
    }
    const bool success = test_pattern(durations, count);
    free(durations);
    mu_check(success);
}

/* Recorded remote controls */

static void test_receiver_callback(
    SubGhzReceiver* receiver,
    SubGhzProtocolDecoderBase* decoder,
    void* context) {
    UNUSED(decoder);
    size_t* count = context;
    subghz_receiver_reset(receiver);
    *count = *count + 1;
}

static void test_stream_callback(bool level, uint32_t duration, void* context) {
    const LevelDuration pulse = level_duration_make(level, duration);
    furi_stream_buffer_send(context, &pulse, sizeof(pulse), 0);
}

typedef struct {
    SubGhzFileEncoderWorker* worker;
    volatile size_t pulses;
} TestFile;

static LevelDuration test_file_yield(void* context) {
    TestFile* file = context;
    const LevelDuration pulse = subghz_file_encoder_worker_get_level_duration(file->worker);
    if(!level_duration_is_reset(pulse) && !level_duration_is_wait(pulse)) {
        file->pulses = file->pulses + 1;
    }
    return pulse;
}

static SubGhzFileEncoderWorker* test_file_open(const char* path) {
    SubGhzFileEncoderWorker* worker = subghz_file_encoder_worker_alloc();
    if(subghz_file_encoder_worker_start(worker, path, NULL)) {
        furi_delay_ms(100);
        return worker;
    }
    subghz_file_encoder_worker_free(worker);
    return NULL;
}

static void test_file_close(SubGhzFileEncoderWorker* worker) {
    if(subghz_file_encoder_worker_is_running(worker)) subghz_file_encoder_worker_stop(worker);
    subghz_file_encoder_worker_free(worker);
}

/** Decode a recording directly, and again after it went through the hardware */
static bool test_recording(const char* path) {
    size_t expected = 0;
    size_t received = 0;
    SubGhzEnvironment* environment = subghz_environment_alloc();
    subghz_environment_set_protocol_registry(environment, (void*)&subghz_protocol_registry);
    SubGhzReceiver* receiver = subghz_receiver_alloc_init(environment);
    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);
    bool success = false;

    SubGhzFileEncoderWorker* worker = test_file_open(path);
    if(worker) {
        subghz_receiver_set_rx_callback(receiver, test_receiver_callback, &expected);
        while(true) {
            const LevelDuration pulse = subghz_file_encoder_worker_get_level_duration(worker);
            if(level_duration_is_reset(pulse)) break;
            if(level_duration_is_wait(pulse)) {
                furi_delay_ms(1);
                continue;
            }
            subghz_receiver_decode(
                receiver, level_duration_get_level(pulse), level_duration_get_duration(pulse));
        }
        test_file_close(worker);
    }

    worker = test_file_open(path);
    if(worker) {
        FuriStreamBuffer* stream =
            furi_stream_buffer_alloc(4096 * sizeof(LevelDuration), sizeof(LevelDuration));
        subghz_receiver_reset(receiver);
        subghz_receiver_set_rx_callback(receiver, test_receiver_callback, &received);

        furi_hal_subghz_set_loopback(true);
        furi_hal_subghz_start_async_rx(test_stream_callback, stream);
        TestFile file = {.worker = worker};
        size_t pulses = 0;
        furi_hal_subghz_start_async_tx(test_file_yield, &file);
        const uint32_t start = furi_get_tick();
        while(true) {
            LevelDuration pulse;
            if(furi_stream_buffer_receive(stream, &pulse, sizeof(pulse), 50) == sizeof(pulse)) {
                pulses++;
                subghz_receiver_decode(
                    receiver, level_duration_get_level(pulse), level_duration_get_duration(pulse));
            } else if(furi_hal_subghz_is_async_tx_complete()) {
                success = true;
                break;
            }
            if(furi_get_tick() - start > TIMEOUT) break;
        }
        furi_hal_subghz_stop_async_tx();
        furi_hal_subghz_stop_async_rx();
        furi_stream_buffer_free(stream);
        test_file_close(worker);

        printf(
            "%zu of %zu pulses, %lu edges missed\r\n",
            pulses,
            file.pulses,
            furi_hal_subghz_get_missed_edges());
        /* The transmitter refills its memory in an interrupt, with the file as the source. That
         * delays the receiver now and then, unlike in test_reception_under_load. */
        if(furi_hal_subghz_get_missed_edges() > file.pulses / 200) success = false;
    }

    subghz_receiver_free(receiver);
    subghz_environment_free(environment);

    printf("%s: %zu packets, %zu through the hardware\r\n", path, expected, received);
    /* A pulse can be a microsecond longer or shorter, which is enough to change the result for
     * a packet at the limits of its decoder */
    const size_t difference = received > expected ? received - expected : expected - received;
    return success && expected && difference <= 1 + expected / 10;
}

/* Reception alone, while the rest of the firmware is busy */

#define LOAD_PULSE_US (50)
#define LOAD_TIME_MS  (5000)

static int32_t test_load_storage(void* context) {
    volatile bool* running = context;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    uint8_t* buffer = malloc(4096);
    size_t total = 0;
    while(*running) {
        if(!storage_file_open(
               file, UNIT_TESTS_PATH("security_pls_2_0_raw.sub"), FSAM_READ, FSOM_OPEN_EXISTING)) {
            break;
        }
        size_t size;
        while(*running && (size = storage_file_read(file, buffer, 4096))) {
            total += size;
        }
        storage_file_close(file);
    }
    free(buffer);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return total;
}

static void test_load_draw(Canvas* canvas, void* context) {
    UNUSED(context);
    const int32_t x = furi_get_tick() / 10 % 64;
    canvas_draw_box(canvas, x, 8, 64, 48);
}

MU_TEST(test_reception_under_load) {
    volatile bool running = true;
    FuriThread* thread = furi_thread_alloc_ex("TestLoad", 4096, test_load_storage, (void*)&running);
    furi_thread_start(thread);
    Gui* gui = furi_record_open(RECORD_GUI);
    ViewPort* view_port = view_port_alloc();
    view_port_draw_callback_set(view_port, test_load_draw, NULL);
    gui_add_view_port(gui, view_port, GuiLayerFullscreen);
    FuriStreamBuffer* stream =
        furi_stream_buffer_alloc(4096 * sizeof(LevelDuration), sizeof(LevelDuration));

    furi_hal_subghz_set_loopback(true);
    furi_hal_subghz_start_async_rx(test_stream_callback, stream);

    /* The hardware repeats this on its own. furi_hal_subghz_start_async_tx() would refill its
     * memory in an interrupt, which delays the receiver. */
    rmt_symbol_word_t symbols[40];
    for(size_t i = 0; i < COUNT_OF(symbols); i++) {
        symbols[i] = (rmt_symbol_word_t){
            .level0 = 1,
            .duration0 = LOAD_PULSE_US,
            .level1 = 0,
            .duration1 = LOAD_PULSE_US,
        };
    }
    rmt_channel_handle_t channel;
    rmt_encoder_handle_t encoder;
    const rmt_tx_channel_config_t channel_config = {
        .gpio_num = BOARD_PIN_CC1101_GDO0,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 1000000,
        .mem_block_symbols = 48,
        .trans_queue_depth = 1,
    };
    const rmt_copy_encoder_config_t encoder_config = {};
    const rmt_transmit_config_t transmit_config = {.loop_count = -1};
    furi_check(rmt_new_tx_channel(&channel_config, &channel) == ESP_OK);
    furi_check(rmt_new_copy_encoder(&encoder_config, &encoder) == ESP_OK);
    furi_check(rmt_enable(channel) == ESP_OK);
    furi_check(
        rmt_transmit(channel, encoder, symbols, sizeof(symbols), &transmit_config) == ESP_OK);

    size_t pulses = 0;
    size_t wrong = 0;
    size_t frames = 0;
    uint32_t last_frame = 0;
    const uint32_t start = furi_get_tick();
    while(furi_get_tick() - start < LOAD_TIME_MS) {
        LevelDuration pulse[64];
        const size_t size = furi_stream_buffer_receive(stream, pulse, sizeof(pulse), 10);
        for(size_t i = 0; i < size / sizeof(LevelDuration); i++) {
            const int32_t error = (int32_t)level_duration_get_duration(pulse[i]) - LOAD_PULSE_US;
            /* Not the first one, before the start of the signal */
            if(pulses++ && ABS(error) > TOLERANCE) wrong++;
        }
        if(furi_get_tick() - last_frame > 30) {
            last_frame = furi_get_tick();
            view_port_update(view_port);
            frames++;
        }
    }
    const uint32_t missed = furi_hal_subghz_get_missed_edges();

    furi_check(rmt_disable(channel) == ESP_OK);
    furi_check(rmt_del_encoder(encoder) == ESP_OK);
    furi_check(rmt_del_channel(channel) == ESP_OK);
    furi_hal_subghz_stop_async_rx();
    furi_hal_subghz_set_loopback(false);

    running = false;
    furi_thread_join(thread);
    printf(
        "%zu pulses of %u us, %zu wrong, %lu edges missed, %zu frames, %ld KiB read\r\n",
        pulses,
        LOAD_PULSE_US,
        wrong,
        missed,
        frames,
        furi_thread_get_return_code(thread) / 1024);
    furi_thread_free(thread);
    gui_remove_view_port(gui, view_port);
    view_port_free(view_port);
    furi_record_close(RECORD_GUI);
    furi_stream_buffer_free(stream);

    mu_check(pulses > 1000 * LOAD_TIME_MS / LOAD_PULSE_US * 9 / 10);
    mu_check(missed == 0);
}

MU_TEST(test_recordings) {
    static const char* const files[] = {
        UNIT_TESTS_PATH("princeton_raw.sub"),
        UNIT_TESTS_PATH("came_raw.sub"),
        UNIT_TESTS_PATH("nice_flo_raw.sub"),
        UNIT_TESTS_PATH("holtek_ht12x_raw.sub"),
        UNIT_TESTS_PATH("security_pls_2_0_raw.sub"),
        UNIT_TESTS_PATH("honeywell_wdb_raw.sub"),
        UNIT_TESTS_PATH("somfy_telis_raw.sub"),
    };
    for(size_t i = 0; i < COUNT_OF(files); i++) {
        mu_check(test_recording(files[i]));
    }
}

MU_TEST_SUITE(test_loopback) {
    MU_RUN_TEST(test_pulse_lengths);
    MU_RUN_TEST(test_fast_signal);
    MU_RUN_TEST(test_reception_under_load);
    MU_RUN_TEST(test_recordings);
}

int run_minunit_test_loopback(void) {
    MU_RUN_SUITE(test_loopback);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_loopback)
