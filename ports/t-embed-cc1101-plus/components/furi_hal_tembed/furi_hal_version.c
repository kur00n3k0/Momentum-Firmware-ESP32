/**
 * @file furi_hal_version.c
 * Device identity. There is no factory data (OTP) on this board, the name comes from the
 * MAC address.
 */
#include <furi_hal_version.h>
#include <furi_hal_rtc.h>
#include <furi.h>

#include <momentum/settings.h>

#include <esp_mac.h>

#define TAG "FuriHalVersion"

/* Not one of the Flipper targets: they stand for their hardware and for ARM code */
#define FURI_HAL_VERSION_HW_TARGET (83)

#define AD_TYPE_COMPLETE_LOCAL_NAME (0x09)

typedef struct {
    char name[FURI_HAL_VERSION_ARRAY_NAME_LENGTH];
    char device_name[FURI_HAL_VERSION_DEVICE_NAME_LENGTH]; /**< with the BLE AD type in front */
    char ble_name[FURI_HAL_VERSION_DEVICE_NAME_LENGTH]; /**< the same for Bluetooth */
    uint8_t mac[8]; /**< padded with zeros to the size of the UID */
    uint8_t ble_mac[6]; /**< lowest byte first, like on the Flipper */
} FuriHalVersion;

static FuriHalVersion furi_hal_version = {};

/* Same length and pattern as the names of the Flippers: pronounceable */
static void furi_hal_version_make_name(char* name) {
    static const char consonants[] = "bcdfghklmnprstvz";
    static const char vowels[] = "aeiouyae";
    /* FNV-1a, neighbouring MAC addresses must not give similar names */
    uint32_t hash = 2166136261UL;
    for(size_t i = 0; i < 6; i++) {
        hash = (hash ^ furi_hal_version.mac[i]) * 16777619UL;
    }
    hash ^= hash >> 15;
    for(size_t i = 0; i < 6; i += 2) {
        name[i] = consonants[hash % 16];
        hash /= 16;
        name[i + 1] = vowels[hash % 8];
        hash /= 8;
    }
    name[0] -= 'a' - 'A';
    name[6] = '\0';
}

void furi_hal_version_set_name(const char* name) {
    if(name == NULL) name = version_get_custom_name(NULL);

    if(name != NULL && strlen(name)) {
        strlcpy(furi_hal_version.name, name, sizeof(furi_hal_version.name));
    } else {
        furi_hal_version_make_name(furi_hal_version.name);
    }
    snprintf(
        furi_hal_version.device_name,
        sizeof(furi_hal_version.device_name),
        "%c%s",
        AD_TYPE_COMPLETE_LOCAL_NAME,
        furi_hal_version.name);
    /* The phone application only lists devices with this prefix */
    snprintf(
        furi_hal_version.ble_name,
        sizeof(furi_hal_version.ble_name),
        "%cFlipper %s",
        AD_TYPE_COMPLETE_LOCAL_NAME,
        furi_hal_version.name);
}

void furi_hal_version_init(void) {
    furi_check(esp_efuse_mac_get_default(furi_hal_version.mac) == ESP_OK);
    uint8_t ble_mac[6];
    furi_check(esp_read_mac(ble_mac, ESP_MAC_BT) == ESP_OK);
    for(size_t i = 0; i < sizeof(ble_mac); i++)
        furi_hal_version.ble_mac[i] = ble_mac[5 - i];
    furi_hal_version_set_name(NULL);
    furi_hal_rtc_set_register(FuriHalRtcRegisterVersion, (uint32_t)version_get());
    FURI_LOG_I(TAG, "Init OK");
}

bool furi_hal_version_do_i_belong_here(void) {
    return true;
}

const char* furi_hal_version_get_model_name(void) {
    return "T-Embed";
}

const char* furi_hal_version_get_model_code(void) {
    return "CC1101 Plus";
}

/* The certifications of the Flipper do not apply to this device */

const char* furi_hal_version_get_fcc_id(void) {
    return "-";
}

const char* furi_hal_version_get_ic_id(void) {
    return "-";
}

const char* furi_hal_version_get_mic_id(void) {
    return "-";
}

const char* furi_hal_version_get_srrc_id(void) {
    return "-";
}

const char* furi_hal_version_get_ncc_id(void) {
    return "-";
}

FuriHalVersionOtpVersion furi_hal_version_get_otp_version(void) {
    return FuriHalVersionOtpVersionEmpty;
}

uint8_t furi_hal_version_get_hw_version(void) {
    return 0;
}

uint8_t furi_hal_version_get_hw_target(void) {
    return FURI_HAL_VERSION_HW_TARGET;
}

uint8_t furi_hal_version_get_hw_body(void) {
    return 0;
}

FuriHalVersionColor furi_hal_version_get_hw_color(void) {
    return momentum_settings.spoof_color;
}

uint8_t furi_hal_version_get_hw_connect(void) {
    return 0;
}

FuriHalVersionRegion furi_hal_version_get_hw_region(void) {
    /* Nobody has programmed one into the device, and unlike "unknown", which allows all
     * frequencies, this one waits for the user to choose. See apps/region_tembed.c. */
    return FuriHalVersionRegionWorld;
}

const char* furi_hal_version_get_hw_region_name(void) {
    return "R04";
}

FuriHalVersionRegion furi_hal_version_get_hw_region_otp(void) {
    return furi_hal_version_get_hw_region();
}

const char* furi_hal_version_get_hw_region_name_otp(void) {
    return furi_hal_version_get_hw_region_name();
}

FuriHalVersionDisplay furi_hal_version_get_hw_display(void) {
    return FuriHalVersionDisplayUnknown;
}

uint32_t furi_hal_version_get_hw_timestamp(void) {
    return 0;
}

const char* furi_hal_version_get_name_ptr(void) {
    return furi_hal_version.name;
}

const char* furi_hal_version_get_device_name_ptr(void) {
    return furi_hal_version.device_name + 1;
}

const char* furi_hal_version_get_ble_local_device_name_ptr(void) {
    return furi_hal_version.ble_name;
}

const uint8_t* furi_hal_version_get_ble_mac(void) {
    return furi_hal_version.ble_mac;
}

const struct Version* furi_hal_version_get_firmware_version(void) {
    return version_get();
}

size_t furi_hal_version_uid_size(void) {
    return sizeof(furi_hal_version.mac);
}

const uint8_t* furi_hal_version_uid_default(void) {
    return furi_hal_version.mac;
}

const uint8_t* furi_hal_version_uid(void) {
    const char* name = version_get_custom_name(NULL);
    return name ? (const uint8_t*)name : furi_hal_version_uid_default();
}
