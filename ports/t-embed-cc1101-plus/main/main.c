/**
 * @file main.c
 * Boot flow, the counterpart of targets/f7/src/main.c
 *
 * The scheduler is already running when app_main() is called. It initializes Furi, hands
 * over to InitSrv and returns. InitSrv then stays around to reap finished threads.
 */
#include <furi.h>
#include <furi_hal.h>
#include <furi_esp.h>

#ifdef CONFIG_TEMBED_APP_FIRMWARE
#include <flipper.h>
#endif

#include <esp_app_desc.h>
#include <esp_system.h>

#include "app.h"

#define TAG "Main"

#ifdef CONFIG_TEMBED_APP_CRASHTEST
int32_t tembed_app(void* context) {
    UNUSED(context);
    furi_delay_ms(100);
    furi_check(false, "crash path test");
    return 0;
}
#endif

#ifdef CONFIG_TEMBED_APP_FIRMWARE

static void start_app(void) {
    furi_hal_init();
    flipper_init();
}

#else

static void start_app(void) {
    FuriThread* thread = furi_thread_alloc_ex("App", 4096, tembed_app, NULL);
    furi_thread_start(thread);
}

#endif

static int32_t init_thread(void* context) {
    UNUSED(context);

    const esp_app_desc_t* app = esp_app_get_description();
    FURI_LOG_I(TAG, "Momentum T-Embed port %s, ESP-IDF %s", app->version, app->idf_ver);
    FURI_LOG_I(
        TAG,
        "Reset reason %d, heap free %zu, internal %zu",
        (int)esp_reset_reason(),
        memmgr_get_free_heap(),
        memmgr_pool_get_free());

    bool start = true;
    const char* crash = furi_port_crash_get_message();
    if(crash) {
        FURI_LOG_W(TAG, "Previous run crashed: %s", crash);
        furi_port_crash_clear();
#ifdef CONFIG_TEMBED_APP_CRASHTEST
        FURI_LOG_I(TAG, "CRASHTEST PASS");
        start = false;
#endif
    }

    if(start) start_app();

    furi_background();

    return 0;
}

void app_main(void) {
    furi_init();

#ifdef CONFIG_TEMBED_APP_FIRMWARE
    furi_hal_init_early();
    furi_hal_rtc_set_boot_mode(FuriHalRtcBootModeNormal);
    furi_hal_set_is_normal_boot(true);
#endif

    FuriThread* thread = furi_thread_alloc_ex("InitSrv", 2048, init_thread, NULL);
    furi_thread_set_priority(thread, FuriThreadPriorityInit);
    furi_thread_start(thread);

    furi_run();
}
