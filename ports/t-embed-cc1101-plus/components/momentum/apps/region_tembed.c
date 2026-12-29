/**
 * Choice of the region
 *
 * The Flipper gets the rules for transmitting from the mobile app, which stores them in a
 * file. Here the user writes the same file with a command. There is no default: until then
 * the radio only receives.
 */
#include <cli/cli_main_commands.h>
#include <furi.h>
#include <furi_hal_region.h>
#include <storage/storage.h>

#include <flipper.pb.h>
#include <pb_encode.h>

/* Same as applications/services/region/region.c */
#define REGION_PATH INT_PATH(".region_data")

/* targets/f7/furi_hal/furi_hal_region.c */
extern const FuriHalRegion furi_hal_region_eu_ru;
extern const FuriHalRegion furi_hal_region_us_ca_au;
extern const FuriHalRegion furi_hal_region_jp;

static const FuriHalRegion* const regions[] = {
    &furi_hal_region_eu_ru,
    &furi_hal_region_us_ca_au,
    &furi_hal_region_jp,
};

static bool region_stream_write(pb_ostream_t* stream, const pb_byte_t* data, size_t size) {
    return storage_file_write(stream->state, data, size) == size;
}

static bool region_encode_bands(pb_ostream_t* stream, const pb_field_t* field, void* const* arg) {
    const FuriHalRegion* region = *arg;
    for(size_t i = 0; i < region->bands_count; i++) {
        const PB_Region_Band band = {
            .start = region->bands[i].start,
            .end = region->bands[i].end,
            .power_limit = region->bands[i].power_limit,
            .duty_cycle = region->bands[i].duty_cycle,
        };
        if(!pb_encode_tag_for_field(stream, field)) return false;
        if(!pb_encode_submessage(stream, PB_Region_Band_fields, &band)) return false;
    }
    return true;
}

static bool region_save(const FuriHalRegion* region) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    const size_t code_size = strlen(region->country_code);
    pb_bytes_array_t* code = malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(code_size));
    code->size = code_size;
    memcpy(code->bytes, region->country_code, code_size);
    const PB_Region message = {
        .country_code = code,
        .bands = {.funcs.encode = region_encode_bands, .arg = (void*)region},
    };

    pb_ostream_t stream = {
        .callback = region_stream_write, .state = file, .max_size = SIZE_MAX};
    const bool success = storage_file_open(file, REGION_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS) &&
                         pb_encode(&stream, PB_Region_fields, &message);

    free(code);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return success;
}

static void region_apply(const FuriHalRegion* region) {
    const size_t size = sizeof(FuriHalRegion) + region->bands_count * sizeof(FuriHalRegionBand);
    FuriHalRegion* copy = malloc(size);
    memcpy(copy, region, size);
    furi_hal_region_set(copy);
}

static void region_print(void) {
    const FuriHalRegion* region = furi_hal_region_get();
    if(!region) {
        printf("No region, transmitting is blocked\r\n");
        return;
    }
    printf("Region %s, transmitting is allowed at\r\n", region->country_code);
    for(size_t i = 0; i < region->bands_count; i++) {
        printf("  %lu - %lu Hz\r\n", region->bands[i].start, region->bands[i].end);
    }
}

static void region_command(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(pipe);
    UNUSED(context);

    if(furi_string_empty(args)) {
        region_print();
        printf("Change it with \"region <EU|US|JP>\". Choose the one you are in.\r\n");
        return;
    }
    for(size_t i = 0; i < COUNT_OF(regions); i++) {
        if(furi_string_cmpi_str(args, regions[i]->country_code) != 0) continue;
        if(!region_save(regions[i])) {
            printf("Cannot write " REGION_PATH "\r\n");
            return;
        }
        region_apply(regions[i]);
        region_print();
        return;
    }
    cli_print_usage("region", "<EU|US|JP>", furi_string_get_cstr(args));
}

void region_tembed_on_system_start(void);
void region_tembed_on_system_start(void) {
    CliRegistry* registry = furi_record_open(RECORD_CLI);
    cli_registry_add_command(registry, "region", CliCommandFlagDefault, region_command, NULL);
    furi_record_close(RECORD_CLI);
}
