/**
 * CLI commands
 *
 * On the Flipper most commands are plugins on the SD card. Those are ARM code, so the port
 * links them in and registers them here.
 */
#include <cli/cli_main_commands.h>
#include <flipper_application/flipper_application.h>
#include <furi.h>
#include <furi_hal_display.h>
#include <linked_apps.h>

#include <esp_core_dump.h>
#include <esp_system.h>

#define CLI_PLUGINS(X) \
    X(clear)           \
    X(date)            \
    X(input)           \
    X(led)             \
    X(loader)          \
    X(power)           \
    X(src)             \
    X(sysctl)          \
    X(top)             \
    X(uptime)

#define CLI_PLUGIN_DECLARE(name) const FlipperAppPluginDescriptor* cli_##name##_ep(void);
CLI_PLUGINS(CLI_PLUGIN_DECLARE)

/* No GPIO header, so no "gpio" command */
void cli_command_gpio(PipeSide* pipe, FuriString* args, void* context);
void cli_command_gpio(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(pipe);
    UNUSED(args);
    UNUSED(context);
}

/* The content of the display, one hexadecimal line per row of 8 pixels. tools/cli.py
 * makes a picture of it. */
static void cli_command_screen(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(pipe);
    UNUSED(args);
    UNUSED(context);

    const size_t size = FURI_HAL_DISPLAY_WIDTH * FURI_HAL_DISPLAY_HEIGHT / 8;
    uint8_t* buffer = malloc(size);
    furi_hal_display_get_buffer(buffer);
    for(size_t i = 0; i < size; i++) {
        printf("%02x", buffer[i]);
        if(i % FURI_HAL_DISPLAY_WIDTH == FURI_HAL_DISPLAY_WIDTH - 1) printf("\r\n");
    }
    free(buffer);
}

/* Why the firmware has started, and what the last crash was. "crash clear" forgets it. For
 * the complete dump see docs/bringup.md. */
static void cli_command_crash(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(pipe);
    UNUSED(context);

    static const char* const reasons[] = {
        [ESP_RST_POWERON] = "power on",
        [ESP_RST_SW] = "restart",
        [ESP_RST_PANIC] = "crash",
        [ESP_RST_INT_WDT] = "interrupt watchdog",
        [ESP_RST_TASK_WDT] = "task watchdog",
        [ESP_RST_DEEPSLEEP] = "switched on",
        [ESP_RST_BROWNOUT] = "low voltage",
        [ESP_RST_USB] = "USB",
    };
    const esp_reset_reason_t reason = esp_reset_reason();
    const char* text = (size_t)reason < COUNT_OF(reasons) ? reasons[reason] : NULL;
    printf("Last start: %s (%d)\r\n", text ? text : "other", (int)reason);

    if(furi_string_equal(args, "clear")) {
        esp_core_dump_image_erase();
    }
    if(esp_core_dump_image_check() != ESP_OK) {
        printf("No crash stored\r\n");
        return;
    }

    esp_core_dump_summary_t* summary = malloc(sizeof(esp_core_dump_summary_t));
    char message[128];
    if(esp_core_dump_get_summary(summary) == ESP_OK) {
        printf(
            "Stored crash: thread %s, pc 0x%08lx, firmware %.9s\r\nBacktrace:",
            summary->exc_task,
            summary->exc_pc,
            (const char*)summary->app_elf_sha256);
        for(size_t i = 0; i < summary->exc_bt_info.depth; i++) {
            printf(" 0x%08lx", summary->exc_bt_info.bt[i]);
        }
        printf("\r\n");
    }
    if(esp_core_dump_get_panic_reason(message, sizeof(message)) == ESP_OK) {
        printf("Message: %s\r\n", message);
    }
    free(summary);
}

static void
    cli_tembed_add_plugin(CliRegistry* registry, const FlipperAppPluginDescriptor* plugin) {
    const CliCommandDescriptor* command = plugin->entry_point;
    cli_registry_add_command_ex(
        registry,
        command->name,
        command->flags,
        command->execute_callback,
        NULL,
        command->stack_depth);
}

void cli_tembed_on_system_start(void);
void cli_tembed_on_system_start(void) {
    CliRegistry* registry = furi_record_open(RECORD_CLI);

#define CLI_PLUGIN_ADD(name) cli_tembed_add_plugin(registry, cli_##name##_ep());
    CLI_PLUGINS(CLI_PLUGIN_ADD)
    for(size_t i = 0; i < LINKED_PLUGINS_COUNT; i++) {
        if(strncmp(LINKED_PLUGINS[i].appid, "cli_", strlen("cli_")) == 0) {
            cli_tembed_add_plugin(registry, LINKED_PLUGINS[i].entry_point());
        }
    }
    cli_registry_add_command(
        registry, "screen", CliCommandFlagParallelSafe, cli_command_screen, NULL);

    cli_registry_add_command(
        registry, "crash", CliCommandFlagParallelSafe, cli_command_crash, NULL);

    furi_record_close(RECORD_CLI);
}
