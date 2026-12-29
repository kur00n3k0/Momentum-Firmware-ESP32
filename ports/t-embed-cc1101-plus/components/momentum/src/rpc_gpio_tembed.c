/**
 * @file rpc_gpio_tembed.c
 * Replaces applications/services/rpc/rpc_gpio.c
 *
 * The messages address the pins of the Flipper's header, which this board does not have. A
 * request without a handler is answered with "not implemented". What remains is the switch
 * for the 5 V output.
 */
#include <flipper.pb.h>
#include <furi.h>
#include <furi_hal_power.h>
#include <power/power_service/power.h>
#include <rpc/rpc_i.h>

static void rpc_system_gpio_get_otg_mode(const PB_Main* request, void* context) {
    furi_assert(request);
    RpcSession* session = context;

    PB_Main* response = malloc(sizeof(PB_Main));
    response->command_id = request->command_id;
    response->which_content = PB_Main_gpio_get_otg_mode_response_tag;
    response->content.gpio_get_otg_mode_response.mode =
        furi_hal_power_is_otg_enabled() ? PB_Gpio_GpioOtgMode_ON : PB_Gpio_GpioOtgMode_OFF;
    rpc_send_and_release(session, response);
    free(response);
}

static void rpc_system_gpio_set_otg_mode(const PB_Main* request, void* context) {
    furi_assert(request);
    RpcSession* session = context;

    Power* power = furi_record_open(RECORD_POWER);
    power_enable_otg(power, request->content.gpio_set_otg_mode.mode == PB_Gpio_GpioOtgMode_ON);
    furi_record_close(RECORD_POWER);
    rpc_send_and_release_empty(session, request->command_id, PB_CommandStatus_OK);
}

void* rpc_system_gpio_alloc(RpcSession* session) {
    furi_assert(session);
    RpcHandler handler = {.context = session};

    handler.message_handler = rpc_system_gpio_get_otg_mode;
    rpc_add_handler(session, PB_Main_gpio_get_otg_mode_tag, &handler);
    handler.message_handler = rpc_system_gpio_set_otg_mode;
    rpc_add_handler(session, PB_Main_gpio_set_otg_mode_tag, &handler);
    return NULL;
}
