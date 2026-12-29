/**
 * @file furi_hal_flash.c
 * Only the free space in the application partition, for the storage settings
 */
#include <furi_hal_flash.h>

#include <esp_image_format.h>
#include <esp_ota_ops.h>

const void* furi_hal_flash_get_free_start_address(void) {
    const esp_partition_t* partition = esp_ota_get_running_partition();
    const esp_partition_pos_t position = {.offset = partition->address, .size = partition->size};
    esp_image_metadata_t metadata = {};
    if(esp_image_get_metadata(&position, &metadata) != ESP_OK) {
        return furi_hal_flash_get_free_end_address();
    }
    return (const void*)(partition->address + metadata.image_len);
}

const void* furi_hal_flash_get_free_end_address(void) {
    const esp_partition_t* partition = esp_ota_get_running_partition();
    return (const void*)(partition->address + partition->size);
}
