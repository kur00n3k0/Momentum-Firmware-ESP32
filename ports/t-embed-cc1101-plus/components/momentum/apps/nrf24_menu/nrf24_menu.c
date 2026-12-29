/**
 * @file nrf24_menu.c
 * Main menu entry for the nRF24 applications of the SD card
 *
 * The radio is on the board, the applications are the usual Flipper ones. They are started
 * by path because the loader only finds external applications on the card that way. The
 * menu queues itself behind the application it starts, so it is there again when that one
 * ends.
 */
#include <furi.h>
#include <gui/gui.h>
#include <gui/modules/submenu.h>
#include <gui/view_dispatcher.h>
#include <loader/loader.h>
#include <storage/storage.h>

typedef struct {
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    Gui* gui;
} Nrf24MenuApp;

static const struct {
    const char* name;
    const char* path;
} nrf24_apps[] = {
    {"Scanner", EXT_PATH("apps/GPIO/NRF24/nrf24scan.fap")},
    {"Sniffer", EXT_PATH("apps/GPIO/NRF24/nrf24sniff.fap")},
    {"Channel Scan", EXT_PATH("apps/GPIO/NRF24/nrf24channelscanner.fap")},
    {"Batch", EXT_PATH("apps/GPIO/NRF24/nrf24batch.fap")},
    {"Mouse Jacker", EXT_PATH("apps/GPIO/NRF24/nrf24mousejacker.fap")},
};

static void nrf24_menu_start_app(Nrf24MenuApp* app, size_t index) {
    Loader* loader = furi_record_open(RECORD_LOADER);

    loader_enqueue_launch(loader, nrf24_apps[index].path, NULL, LoaderDeferredLaunchFlagGui);

    /* This menu comes back when the application ends */
    FuriString* self = furi_string_alloc();
    if(loader_get_application_launch_path(loader, self)) {
        loader_enqueue_launch(
            loader, furi_string_get_cstr(self), NULL, LoaderDeferredLaunchFlagGui);
    }
    furi_string_free(self);

    furi_record_close(RECORD_LOADER);
    view_dispatcher_stop(app->view_dispatcher);
}

static void nrf24_menu_item_callback(void* context, uint32_t index) {
    Nrf24MenuApp* app = context;
    furi_assert(index < COUNT_OF(nrf24_apps));
    nrf24_menu_start_app(app, index);
}

static bool nrf24_menu_back_callback(void* context) {
    Nrf24MenuApp* app = context;
    view_dispatcher_stop(app->view_dispatcher);
    return true;
}

int32_t nrf24_menu_app(void* p) {
    UNUSED(p);

    Nrf24MenuApp* app = malloc(sizeof(Nrf24MenuApp));
    app->view_dispatcher = view_dispatcher_alloc();
    app->submenu = submenu_alloc();

    submenu_set_header(app->submenu, "nRF24");
    for(size_t i = 0; i < COUNT_OF(nrf24_apps); i++) {
        submenu_add_item(app->submenu, nrf24_apps[i].name, i, nrf24_menu_item_callback, app);
    }

    view_dispatcher_add_view(app->view_dispatcher, 0, submenu_get_view(app->submenu));
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, nrf24_menu_back_callback);

    app->gui = furi_record_open(RECORD_GUI);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);
    view_dispatcher_switch_to_view(app->view_dispatcher, 0);
    view_dispatcher_run(app->view_dispatcher);

    furi_record_close(RECORD_GUI);
    view_dispatcher_remove_view(app->view_dispatcher, 0);
    submenu_free(app->submenu);
    view_dispatcher_free(app->view_dispatcher);
    free(app);

    return 0;
}
