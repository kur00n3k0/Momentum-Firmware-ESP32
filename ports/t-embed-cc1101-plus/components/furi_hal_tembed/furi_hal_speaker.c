/**
 * @file furi_hal_speaker.c
 * Tone generator on the I2S amplifier, in place of the Flipper's buzzer
 */
#include <furi_hal_speaker.h>
#include <furi_hal_speaker_tembed.h>
#include <board_pins.h>

#include <driver/i2s_std.h>
#include <math.h>

#define TAG "FuriHalSpeaker"

#define SPEAKER_SAMPLE_RATE (32000)
#define SPEAKER_FRAMES      (160) /* 5 ms */

/* A Flipper app at full volume is meant for a small buzzer, not for a 3 W amplifier */
#define SPEAKER_MAX_AMPLITUDE (12000.0f)

/* A digital signal has a fixed volume, received noise is loud enough at this one */
#define SPEAKER_SIGNAL_AMPLITUDE (1500.0f)
#define SPEAKER_SIGNAL_PULSES    (512)
/* Keeps the sum of 32 bits far away from an overflow, longer pulses are inaudible anyway */
#define SPEAKER_SIGNAL_MAX_US    (100000)
/* Duration of a sample is not a whole number of microseconds, but one of quarters */
#define SPEAKER_SAMPLE_QUARTERS  (4 * 1000 * 1000 / SPEAKER_SAMPLE_RATE)

typedef struct {
    FuriMutex* mutex; /**< owner of the speaker */
    FuriSemaphore* wake;
    FuriThread* thread;
    i2s_chan_handle_t channel;
    volatile bool playing;
    volatile float frequency;
    volatile float volume;

    volatile bool signal;
    FuriStreamBuffer* pulses; /**< level in bit 31, duration in quarters of a microsecond */
} FuriHalSpeaker;

static FuriHalSpeaker furi_hal_speaker = {};

static void furi_hal_speaker_channel_open(void) {
    i2s_chan_config_t channel_config = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    channel_config.dma_desc_num = 3;
    channel_config.dma_frame_num = SPEAKER_FRAMES;
    channel_config.auto_clear = true;
    furi_check(i2s_new_channel(&channel_config, &furi_hal_speaker.channel, NULL) == ESP_OK);

    const i2s_std_config_t config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SPEAKER_SAMPLE_RATE),
        .slot_cfg =
            I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg =
            {
                .mclk = I2S_GPIO_UNUSED,
                .bclk = BOARD_PIN_SPEAKER_BCLK,
                .ws = BOARD_PIN_SPEAKER_LRCLK,
                .dout = BOARD_PIN_SPEAKER_DIN,
                .din = I2S_GPIO_UNUSED,
            },
    };
    furi_check(i2s_channel_init_std_mode(furi_hal_speaker.channel, &config) == ESP_OK);
}

static int16_t samples[SPEAKER_FRAMES * 2];

static void furi_hal_speaker_write(void) {
    size_t written;
    i2s_channel_write(furi_hal_speaker.channel, samples, sizeof(samples), &written, 100);
}

static void furi_hal_speaker_play_signal(void) {
    uint32_t pulse = 0;
    uint32_t remaining = 0; /* of the pulse */
    float previous = 0;
    float output = 0;

    furi_stream_buffer_reset(furi_hal_speaker.pulses);
    while(furi_hal_speaker.signal) {
        for(size_t i = 0; i < SPEAKER_FRAMES; i++) {
            /* Mean level during the sample. Without data the signal is taken as zero. */
            int32_t sum = 0;
            uint32_t need = SPEAKER_SAMPLE_QUARTERS;
            while(need) {
                if(remaining == 0) {
                    if(furi_stream_buffer_receive(
                           furi_hal_speaker.pulses, &pulse, sizeof(pulse), 0) != sizeof(pulse)) {
                        break;
                    }
                    remaining = pulse & INT32_MAX;
                    continue;
                }
                const uint32_t part = MIN(need, remaining);
                sum += (pulse >> 31) ? (int32_t)part : -(int32_t)part;
                need -= part;
                remaining -= part;
            }

            /* High pass, a constant level is silence */
            const float input = sum * (SPEAKER_SIGNAL_AMPLITUDE / SPEAKER_SAMPLE_QUARTERS);
            output = input - previous + output * 0.99f;
            previous = input;
            samples[i * 2] = samples[i * 2 + 1] = (int16_t)output;
        }
        furi_hal_speaker_write();
    }
}

static int32_t furi_hal_speaker_thread(void* context) {
    UNUSED(context);

    while(true) {
        furi_semaphore_acquire(furi_hal_speaker.wake, FuriWaitForever);
        if(!furi_hal_speaker.playing && !furi_hal_speaker.signal) continue;

        /* The amplifier switches itself off while there is no clock */
        i2s_channel_enable(furi_hal_speaker.channel);
        if(furi_hal_speaker.signal) furi_hal_speaker_play_signal();

        float phase = 0;
        float amplitude = 0;
        bool playing;
        do {
            playing = furi_hal_speaker.playing;
            const float step = furi_hal_speaker.frequency / SPEAKER_SAMPLE_RATE;
            const float volume = playing ? furi_hal_speaker.volume : 0;
            const float target = volume * volume * volume * SPEAKER_MAX_AMPLITUDE;
            /* Changing the amplitude at once would click */
            const float slope = (target - amplitude) / SPEAKER_FRAMES;
            for(size_t i = 0; i < SPEAKER_FRAMES; i++) {
                amplitude += slope;
                samples[i * 2] = samples[i * 2 + 1] =
                    (int16_t)(sinf(phase * 2.0f * (float)M_PI) * amplitude);
                phase += step;
                if(phase >= 1.0f) phase -= 1.0f;
            }
            furi_hal_speaker_write();
        } while(playing);

        /* Let the fade out leave the DMA buffers */
        furi_delay_ms(3 * SPEAKER_FRAMES * 1000 / SPEAKER_SAMPLE_RATE + 1);
        i2s_channel_disable(furi_hal_speaker.channel);
    }

    return 0;
}

void furi_hal_speaker_init(void) {
    furi_assert(furi_hal_speaker.mutex == NULL);
    furi_hal_speaker.mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    furi_hal_speaker.wake = furi_semaphore_alloc(1, 0);
    furi_hal_speaker.pulses =
        furi_stream_buffer_alloc(SPEAKER_SIGNAL_PULSES * sizeof(uint32_t), sizeof(uint32_t));
    furi_hal_speaker_channel_open();

    furi_hal_speaker.thread =
        furi_thread_alloc_service("SpeakerDriver", 1024, furi_hal_speaker_thread, NULL);
    furi_thread_set_priority(furi_hal_speaker.thread, FuriThreadPriorityHigh);
    furi_thread_start(furi_hal_speaker.thread);

    FURI_LOG_I(TAG, "Init OK");
}

void furi_hal_speaker_deinit(void) {
    furi_crash("Not supported");
}

bool furi_hal_speaker_acquire(uint32_t timeout) {
    furi_check(!FURI_IS_IRQ_MODE());
    return furi_mutex_acquire(furi_hal_speaker.mutex, timeout) == FuriStatusOk;
}

void furi_hal_speaker_release(void) {
    furi_check(!FURI_IS_IRQ_MODE());
    furi_check(furi_hal_speaker_is_mine());

    furi_hal_speaker_stop();

    furi_check(furi_mutex_release(furi_hal_speaker.mutex) == FuriStatusOk);
}

bool furi_hal_speaker_is_mine(void) {
    return FURI_IS_IRQ_MODE() ||
           (furi_mutex_get_owner(furi_hal_speaker.mutex) == furi_thread_get_current_id());
}

void furi_hal_speaker_start(float frequency, float volume) {
    furi_check(furi_hal_speaker_is_mine());

    if(volume <= 0) {
        furi_hal_speaker_stop();
        return;
    }

    furi_hal_speaker.signal = false;
    furi_hal_speaker.frequency = CLAMP(frequency, SPEAKER_SAMPLE_RATE / 2.0f, 1.0f);
    furi_hal_speaker.volume = MIN(volume, 1.0f);
    furi_hal_speaker.playing = true;
    furi_semaphore_release(furi_hal_speaker.wake);
}

void furi_hal_speaker_set_volume(float volume) {
    furi_check(furi_hal_speaker_is_mine());
    if(volume <= 0) {
        furi_hal_speaker_stop();
        return;
    }
    furi_hal_speaker.volume = MIN(volume, 1.0f);
}

void furi_hal_speaker_stop(void) {
    furi_check(furi_hal_speaker_is_mine());
    furi_hal_speaker.playing = false;
    furi_hal_speaker.signal = false;
}

void furi_hal_speaker_signal_start(void) {
    furi_check(furi_hal_speaker_is_mine());
    furi_hal_speaker.playing = false;
    furi_hal_speaker.signal = true;
    furi_semaphore_release(furi_hal_speaker.wake);
}

void furi_hal_speaker_signal_stop(void) {
    furi_hal_speaker.signal = false;
}

void furi_hal_speaker_signal_push(bool level, uint32_t duration_us) {
    if(!furi_hal_speaker.signal) return;
    const uint32_t pulse = (level ? (1UL << 31) : 0) | (MIN(duration_us, SPEAKER_SIGNAL_MAX_US) * 4);
    furi_stream_buffer_send(furi_hal_speaker.pulses, &pulse, sizeof(pulse), 0);
}
