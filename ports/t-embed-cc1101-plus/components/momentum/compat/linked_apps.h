/**
 * @file linked_apps.h
 * Plugins that are files on the SD card of the Flipper, and part of the firmware here
 */
#pragma once

#include <flipper_application/flipper_application.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char* appid;
    FlipperApplicationPluginEntryPoint entry_point;
} LinkedPlugin;

extern const LinkedPlugin LINKED_PLUGINS[];
extern const size_t LINKED_PLUGINS_COUNT;

/** Check if a path is the one of a linked application
 *
 * @param      path       e.g. /ext/apps_data/nfc/plugins/nfc_emv.fal
 * @param      appid      e.g. nfc_emv
 * @param      extension  e.g. .fal
 */
static inline bool linked_app_match(const char* path, const char* appid, const char* extension) {
    const char* name = strrchr(path, '/');
    const size_t length = strlen(appid);
    return name && strncmp(name + 1, appid, length) == 0 &&
           strcmp(name + 1 + length, extension) == 0;
}

#ifdef __cplusplus
}
#endif
