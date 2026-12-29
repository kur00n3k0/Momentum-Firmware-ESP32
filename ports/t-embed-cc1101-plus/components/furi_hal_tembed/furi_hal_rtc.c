/**
 * @file furi_hal_rtc.c
 * Time, alarm and the system registers
 *
 * The Flipper keeps both in its battery backed RTC domain. Here the registers live in RTC
 * memory, which survives resets and deep sleep, with a copy in NVS for power losses. The
 * clock runs through resets and deep sleep but starts over after a power loss.
 */
#include <furi_hal_rtc.h>
#include <furi_hal_debug.h>
#include <furi.h>

#include <esp_attr.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <sys/time.h>

#define TAG "FuriHalRtc"

#define RTC_HEADER_MAGIC   0x10F1
#define RTC_HEADER_VERSION 0

#define RTC_NVS_NAMESPACE "furi_hal"
#define RTC_NVS_KEY       "rtc"

/* Settings often change several registers in a row, write the flash once */
#define RTC_SAVE_DELAY_MS (1000)

/* 2025-01-01, any earlier time means that nobody has set the clock */
#define RTC_TIME_VALID (1735689600UL)

typedef struct {
    uint8_t log_level    : 4;
    uint8_t log_reserved : 4;
    uint8_t flags;
    uint8_t boot_mode         : 4;
    uint8_t heap_track_mode   : 2;
    uint8_t locale_units      : 1;
    uint8_t locale_timeformat : 1;
    uint8_t locale_dateformat : 2;
    uint8_t log_device        : 2;
    uint8_t log_baud_rate     : 3;
    uint8_t reserved          : 1;
} SystemReg;

_Static_assert(sizeof(SystemReg) == 4, "SystemReg size mismatch");

typedef union {
    uint32_t value;
    SystemReg reg;
} SystemRegValue;

static RTC_NOINIT_ATTR uint32_t rtc_registers[FuriHalRtcRegisterMAX];
/* Not in the registers, so that a random value after a power loss is not mistaken for one */
static RTC_NOINIT_ATTR uint32_t rtc_registers_check;

typedef struct {
    FuriTimer* save_timer;
    FuriTimer* alarm_timer;
    FuriHalRtcAlarmCallback alarm_callback;
    void* alarm_context;
    DateTime alarm;
    bool alarm_enabled;
    uint32_t alarm_checked; /**< last second compared with the alarm */
} FuriHalRtc;

static FuriHalRtc furi_hal_rtc = {};

static uint32_t rtc_checksum(void) {
    uint32_t sum = 0x5A5AA5A5;
    for(size_t i = 0; i < FuriHalRtcRegisterMAX; i++) {
        sum = (sum << 5 | sum >> 27) ^ rtc_registers[i];
    }
    return sum;
}

static bool rtc_is_valid(void) {
    return rtc_registers[FuriHalRtcRegisterHeader] ==
           (RTC_HEADER_MAGIC | (RTC_HEADER_VERSION << 16));
}

static bool rtc_load(void) {
    nvs_handle_t nvs;
    if(nvs_open(RTC_NVS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) return false;
    size_t size = sizeof(rtc_registers);
    const esp_err_t err = nvs_get_blob(nvs, RTC_NVS_KEY, rtc_registers, &size);
    nvs_close(nvs);
    return err == ESP_OK && size == sizeof(rtc_registers) && rtc_is_valid();
}

static void rtc_save_callback(void* context) {
    UNUSED(context);
    nvs_handle_t nvs;
    if(nvs_open(RTC_NVS_NAMESPACE, NVS_READWRITE, &nvs) != ESP_OK) return;
    /* NVS compares first, equal content does not wear the flash */
    if(nvs_set_blob(nvs, RTC_NVS_KEY, rtc_registers, sizeof(rtc_registers)) == ESP_OK) {
        nvs_commit(nvs);
    }
    nvs_close(nvs);
}

void furi_hal_rtc_init_early(void) {
    esp_err_t err = nvs_flash_init();
    if(err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        furi_check(nvs_flash_erase() == ESP_OK);
        err = nvs_flash_init();
    }
    furi_check(err == ESP_OK);

    if(rtc_registers_check != rtc_checksum() || !rtc_is_valid()) {
        if(!rtc_load()) furi_hal_rtc_reset_registers();
        rtc_registers_check = rtc_checksum();
    }
}

void furi_hal_rtc_deinit_early(void) {
}

static void rtc_alarm_check_callback(void* context) {
    UNUSED(context);
    const uint32_t now = furi_hal_rtc_get_timestamp();
    /* Seconds may be skipped under load, look at all since the last check */
    const uint32_t from = (now - furi_hal_rtc.alarm_checked > 60) ? now - 1 :
                                                                    furi_hal_rtc.alarm_checked;
    furi_hal_rtc.alarm_checked = now;
    if(!furi_hal_rtc.alarm_enabled) return;

    const uint32_t alarm = furi_hal_rtc.alarm.hour * 3600 + furi_hal_rtc.alarm.minute * 60 +
                           furi_hal_rtc.alarm.second;
    for(uint32_t second = from + 1; second <= now; second++) {
        if(second % 86400 == alarm && furi_hal_rtc.alarm_callback) {
            furi_hal_rtc.alarm_callback(furi_hal_rtc.alarm_context);
        }
    }
}

void furi_hal_rtc_init(void) {
    furi_hal_rtc.save_timer = furi_timer_alloc(rtc_save_callback, FuriTimerTypeOnce, NULL);
    furi_hal_rtc.alarm_timer =
        furi_timer_alloc(rtc_alarm_check_callback, FuriTimerTypePeriodic, NULL);

    if(time(NULL) < (time_t)RTC_TIME_VALID) {
        const struct timeval start = {.tv_sec = RTC_TIME_VALID};
        settimeofday(&start, NULL);
    }

    furi_log_set_level(furi_hal_rtc_get_log_level());

    FURI_LOG_I(TAG, "Init OK");
}

void furi_hal_rtc_prepare_for_shutdown(void) {
    furi_timer_stop(furi_hal_rtc.save_timer);
    rtc_save_callback(NULL);
}

void furi_hal_rtc_sync_shadow(void) {
}

void furi_hal_rtc_reset_registers(void) {
    memset(rtc_registers, 0, sizeof(rtc_registers));
    furi_hal_rtc_set_register(
        FuriHalRtcRegisterHeader, RTC_HEADER_MAGIC | (RTC_HEADER_VERSION << 16));
}

uint32_t furi_hal_rtc_get_register(FuriHalRtcRegister reg) {
    furi_check(reg < FuriHalRtcRegisterMAX);
    return rtc_registers[reg];
}

void furi_hal_rtc_set_register(FuriHalRtcRegister reg, uint32_t value) {
    furi_check(reg < FuriHalRtcRegisterMAX);

    FURI_CRITICAL_ENTER();
    const bool changed = rtc_registers[reg] != value;
    rtc_registers[reg] = value;
    rtc_registers_check = rtc_checksum();
    FURI_CRITICAL_EXIT();

    if(changed && furi_hal_rtc.save_timer && !furi_kernel_is_irq_or_masked()) {
        furi_timer_start(furi_hal_rtc.save_timer, furi_ms_to_ticks(RTC_SAVE_DELAY_MS));
    }
}

#define RTC_SYSTEM_SET(field, new_value)                                                      \
    do {                                                                                      \
        SystemRegValue data = {.value = furi_hal_rtc_get_register(FuriHalRtcRegisterSystem)}; \
        data.reg.field = (new_value);                                                         \
        furi_hal_rtc_set_register(FuriHalRtcRegisterSystem, data.value);                      \
    } while(0)

static SystemReg rtc_system_get(void) {
    const SystemRegValue data = {.value = furi_hal_rtc_get_register(FuriHalRtcRegisterSystem)};
    return data.reg;
}

void furi_hal_rtc_set_log_level(uint8_t level) {
    RTC_SYSTEM_SET(log_level, level);
    furi_log_set_level(level);
}

uint8_t furi_hal_rtc_get_log_level(void) {
    return rtc_system_get().log_level;
}

/* The log always goes to the USB console, device and baud rate are only remembered */
void furi_hal_rtc_set_log_device(FuriHalRtcLogDevice device) {
    RTC_SYSTEM_SET(log_device, device);
}

FuriHalRtcLogDevice furi_hal_rtc_get_log_device(void) {
    return rtc_system_get().log_device;
}

void furi_hal_rtc_set_log_baud_rate(FuriHalRtcLogBaudRate baud_rate) {
    RTC_SYSTEM_SET(log_baud_rate, baud_rate);
}

FuriHalRtcLogBaudRate furi_hal_rtc_get_log_baud_rate(void) {
    return rtc_system_get().log_baud_rate;
}

void furi_hal_rtc_set_flag(FuriHalRtcFlag flag) {
    RTC_SYSTEM_SET(flags, data.reg.flags | flag);
    if(flag & FuriHalRtcFlagDebug) furi_hal_debug_enable();
}

void furi_hal_rtc_reset_flag(FuriHalRtcFlag flag) {
    RTC_SYSTEM_SET(flags, data.reg.flags & ~flag);
    if(flag & FuriHalRtcFlagDebug) furi_hal_debug_disable();
}

bool furi_hal_rtc_is_flag_set(FuriHalRtcFlag flag) {
    return rtc_system_get().flags & flag;
}

void furi_hal_rtc_set_boot_mode(FuriHalRtcBootMode mode) {
    RTC_SYSTEM_SET(boot_mode, mode);
}

FuriHalRtcBootMode furi_hal_rtc_get_boot_mode(void) {
    return rtc_system_get().boot_mode;
}

void furi_hal_rtc_set_heap_track_mode(FuriHalRtcHeapTrackMode mode) {
    RTC_SYSTEM_SET(heap_track_mode, mode);
}

FuriHalRtcHeapTrackMode furi_hal_rtc_get_heap_track_mode(void) {
    return rtc_system_get().heap_track_mode;
}

void furi_hal_rtc_set_locale_units(FuriHalRtcLocaleUnits value) {
    RTC_SYSTEM_SET(locale_units, value);
}

FuriHalRtcLocaleUnits furi_hal_rtc_get_locale_units(void) {
    return rtc_system_get().locale_units;
}

void furi_hal_rtc_set_locale_timeformat(FuriHalRtcLocaleTimeFormat value) {
    RTC_SYSTEM_SET(locale_timeformat, value);
}

FuriHalRtcLocaleTimeFormat furi_hal_rtc_get_locale_timeformat(void) {
    return rtc_system_get().locale_timeformat;
}

void furi_hal_rtc_set_locale_dateformat(FuriHalRtcLocaleDateFormat value) {
    RTC_SYSTEM_SET(locale_dateformat, value);
}

FuriHalRtcLocaleDateFormat furi_hal_rtc_get_locale_dateformat(void) {
    return rtc_system_get().locale_dateformat;
}

/* The clock holds local time, time zones do not exist in this firmware */

void furi_hal_rtc_set_datetime(DateTime* datetime) {
    furi_check(!FURI_IS_IRQ_MODE());
    furi_check(datetime);

    const struct timeval now = {.tv_sec = datetime_datetime_to_timestamp(datetime)};
    settimeofday(&now, NULL);
}

void furi_hal_rtc_get_datetime(DateTime* datetime) {
    furi_check(!FURI_IS_IRQ_MODE());
    furi_check(datetime);

    datetime_timestamp_to_datetime(furi_hal_rtc_get_timestamp(), datetime);
}

void furi_hal_rtc_set_alarm(const DateTime* datetime, bool enabled) {
    if(datetime) furi_hal_rtc.alarm = *datetime;
    furi_hal_rtc.alarm_enabled = enabled;
}

bool furi_hal_rtc_get_alarm(DateTime* datetime) {
    furi_check(datetime);
    memset(datetime, 0, sizeof(DateTime));
    datetime->hour = furi_hal_rtc.alarm.hour;
    datetime->minute = furi_hal_rtc.alarm.minute;
    datetime->second = furi_hal_rtc.alarm.second;
    return furi_hal_rtc.alarm_enabled;
}

void furi_hal_rtc_set_alarm_callback(FuriHalRtcAlarmCallback callback, void* context) {
    furi_check(!callback || !furi_hal_rtc.alarm_callback);
    furi_hal_rtc.alarm_callback = callback;
    furi_hal_rtc.alarm_context = context;
    if(callback) {
        furi_hal_rtc.alarm_checked = furi_hal_rtc_get_timestamp();
        furi_timer_start(furi_hal_rtc.alarm_timer, furi_ms_to_ticks(1000));
    } else {
        furi_timer_stop(furi_hal_rtc.alarm_timer);
    }
}

void furi_hal_rtc_set_fault_data(uint32_t value) {
    furi_hal_rtc_set_register(FuriHalRtcRegisterFaultData, value);
}

uint32_t furi_hal_rtc_get_fault_data(void) {
    return furi_hal_rtc_get_register(FuriHalRtcRegisterFaultData);
}

void furi_hal_rtc_set_pin_fails(uint32_t value) {
    furi_hal_rtc_set_register(FuriHalRtcRegisterPinFails, value);
}

uint32_t furi_hal_rtc_get_pin_fails(void) {
    return furi_hal_rtc_get_register(FuriHalRtcRegisterPinFails);
}

void furi_hal_rtc_set_pin_value(uint32_t value) {
    furi_hal_rtc_set_register(FuriHalRtcRegisterPinValue, value);
}

uint32_t furi_hal_rtc_get_pin_value(void) {
    return furi_hal_rtc_get_register(FuriHalRtcRegisterPinValue);
}

uint32_t furi_hal_rtc_get_timestamp(void) {
    return time(NULL);
}
