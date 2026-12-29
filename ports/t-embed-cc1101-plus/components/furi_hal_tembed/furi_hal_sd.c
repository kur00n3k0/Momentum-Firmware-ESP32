#include <furi_hal_sd.h>
#include <board_pins.h>
#include <furi.h>

#include <driver/sdspi_host.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <sdmmc_cmd.h>

#include "furi_hal_spi_i.h"

#define TAG "FuriHalSd"

#define SD_BLOCK_SIZE (512)

/* Transfers go through internal RAM, most buffers are in PSRAM */
#define SD_BOUNCE_BLOCKS (8)

#define SD_ATTEMPTS (3)

/* The board does not connect the card detect contact. While there is no card its presence
 * is probed by trying to start it, once per this interval. */
#define SD_PROBE_INTERVAL_MS (3000)

typedef struct {
    FuriMutex* mutex;
    sdmmc_card_t card;
    sdspi_dev_handle_t device;
    bool device_ready;
    bool card_ready;
    uint32_t last_probe;
    uint8_t* bounce;
} FuriHalSd;

static FuriHalSd furi_hal_sd = {};

static void furi_hal_sd_lock(void) {
    furi_check(furi_mutex_acquire(furi_hal_sd.mutex, FuriWaitForever) == FuriStatusOk);
}

static void furi_hal_sd_unlock(void) {
    furi_check(furi_mutex_release(furi_hal_sd.mutex) == FuriStatusOk);
}

/* Mutex is held */
static bool furi_hal_sd_start(void) {
    furi_hal_sd.card_ready = false;
    furi_hal_sd.last_probe = furi_get_tick();

    if(!furi_hal_sd.device_ready) {
        sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
        slot.host_id = FURI_HAL_SPI_HOST;
        slot.gpio_cs = BOARD_PIN_SD_CS;
        slot.wait_for_miso = 127; /* ms, the longest possible */
        if(sdspi_host_init_device(&slot, &furi_hal_sd.device) != ESP_OK) return false;
        furi_hal_sd.device_ready = true;
    }

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = furi_hal_sd.device;
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    memset(&furi_hal_sd.card, 0, sizeof(furi_hal_sd.card));
    furi_hal_sd.card_ready = sdmmc_card_init(&host, &furi_hal_sd.card) == ESP_OK;
    return furi_hal_sd.card_ready;
}

void furi_hal_sd_presence_init(void) {
    if(furi_hal_sd.mutex) return;
    furi_hal_sd.mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    furi_hal_sd.bounce = heap_caps_malloc(SD_BOUNCE_BLOCKS * SD_BLOCK_SIZE, MALLOC_CAP_DMA);
    furi_check(furi_hal_sd.bounce);
    /* ESP-IDF reports every failed attempt to start a card, that is every probe */
    esp_log_level_set("sdmmc_*", ESP_LOG_NONE);
    esp_log_level_set("sdspi_*", ESP_LOG_NONE);
}

/* Called by the storage service once per second */
bool furi_hal_sd_is_present(void) {
    furi_hal_sd_lock();
    if(furi_hal_sd.card_ready) {
        furi_hal_sd.card_ready = sdmmc_get_status(&furi_hal_sd.card) == ESP_OK;
    } else if(
        furi_hal_sd.last_probe == 0 ||
        furi_get_tick() - furi_hal_sd.last_probe > furi_ms_to_ticks(SD_PROBE_INTERVAL_MS)) {
        furi_hal_sd_start();
    }
    const bool present = furi_hal_sd.card_ready;
    furi_hal_sd_unlock();
    return present;
}

uint8_t furi_hal_sd_max_mount_retry_count(void) {
    return 3;
}

FuriStatus furi_hal_sd_init(bool power_reset) {
    /* The card has no power switch */
    UNUSED(power_reset);
    furi_hal_sd_lock();
    const bool ok = furi_hal_sd_start();
    furi_hal_sd_unlock();
    return ok ? FuriStatusOk : FuriStatusError;
}

#ifdef CONFIG_TEMBED_SD_OVERLAY

/* Changed sectors, in a hash table with open addressing */
#define OVERLAY_SIZE (8192)

typedef struct {
    uint32_t sector;
    uint8_t* data; /**< NULL: free entry */
} OverlayEntry;

static OverlayEntry* overlay = NULL;
static size_t overlay_used = 0;

static OverlayEntry* overlay_find(uint32_t sector) {
    if(!overlay) overlay = malloc(sizeof(OverlayEntry) * OVERLAY_SIZE);
    size_t i = (sector * 2654435761UL) % OVERLAY_SIZE;
    while(overlay[i].data && overlay[i].sector != sector) {
        i = (i + 1) % OVERLAY_SIZE;
    }
    return &overlay[i];
}

static esp_err_t card_read(uint8_t* data, uint32_t sector, size_t blocks) {
    const esp_err_t err = sdmmc_read_sectors(&furi_hal_sd.card, data, sector, blocks);
    for(size_t i = 0; i < blocks && err == ESP_OK; i++) {
        const OverlayEntry* entry = overlay_find(sector + i);
        if(entry->data) memcpy(&data[i * SD_BLOCK_SIZE], entry->data, SD_BLOCK_SIZE);
    }
    return err;
}

static esp_err_t card_write(const uint8_t* data, uint32_t sector, size_t blocks) {
    for(size_t i = 0; i < blocks; i++) {
        OverlayEntry* entry = overlay_find(sector + i);
        if(!entry->data) {
            /* Never full, or overlay_find() would not end */
            if(overlay_used >= OVERLAY_SIZE / 2) return ESP_ERR_NO_MEM;
            overlay_used++;
            entry->sector = sector + i;
            entry->data = malloc(SD_BLOCK_SIZE);
        }
        memcpy(entry->data, &data[i * SD_BLOCK_SIZE], SD_BLOCK_SIZE);
    }
    return ESP_OK;
}

#else

static esp_err_t card_read(uint8_t* data, uint32_t sector, size_t blocks) {
    return sdmmc_read_sectors(&furi_hal_sd.card, data, sector, blocks);
}

static esp_err_t card_write(const uint8_t* data, uint32_t sector, size_t blocks) {
    return sdmmc_write_sectors(&furi_hal_sd.card, data, sector, blocks);
}

#endif

/* Moves blocks between the card and the bounce buffer. Cards fail now and then, for example
 * when they take too long to clean up, the usual cure is to start them again. */
static esp_err_t furi_hal_sd_access(bool read, uint32_t sector, size_t blocks) {
    esp_err_t err = ESP_FAIL;
    for(size_t i = 0; i < SD_ATTEMPTS; i++) {
        if(i) {
            FURI_LOG_W(TAG, "%s at %lu: 0x%x, retry", read ? "Read" : "Write", sector, err);
            if(!furi_hal_sd_start()) continue;
        }
        err = read ? card_read(furi_hal_sd.bounce, sector, blocks) :
                     card_write(furi_hal_sd.bounce, sector, blocks);
        if(err == ESP_OK) break;
    }
    return err;
}

static FuriStatus
    furi_hal_sd_transfer(uint8_t* read, const uint8_t* write, uint32_t sector, uint32_t count) {
    furi_hal_sd_lock();
    esp_err_t err = furi_hal_sd.card_ready ? ESP_OK : ESP_ERR_INVALID_STATE;
    while(count && err == ESP_OK) {
        const size_t blocks = MIN(count, (uint32_t)SD_BOUNCE_BLOCKS);
        const size_t size = blocks * SD_BLOCK_SIZE;
        if(write) memcpy(furi_hal_sd.bounce, write, size);
        err = furi_hal_sd_access(read != NULL, sector, blocks);
        if(err != ESP_OK) break;
        if(read) {
            memcpy(read, furi_hal_sd.bounce, size);
            read += size;
        } else {
            write += size;
        }
        sector += blocks;
        count -= blocks;
    }
    furi_hal_sd_unlock();

    if(err != ESP_OK) {
        FURI_LOG_E(TAG, "%s failed at %lu: 0x%x", read ? "Read" : "Write", sector, err);
        return FuriStatusError;
    }
    return FuriStatusOk;
}

FuriStatus furi_hal_sd_read_blocks(uint32_t* buff, uint32_t sector, uint32_t count) {
    furi_check(buff);
    return furi_hal_sd_transfer((uint8_t*)buff, NULL, sector, count);
}

FuriStatus furi_hal_sd_write_blocks(const uint32_t* buff, uint32_t sector, uint32_t count) {
    furi_check(buff);
    return furi_hal_sd_transfer(NULL, (const uint8_t*)buff, sector, count);
}

FuriStatus furi_hal_sd_info(FuriHalSdInfo* info) {
    furi_check(info);
    memset(info, 0, sizeof(FuriHalSdInfo));

    furi_hal_sd_lock();
    const bool ready = furi_hal_sd.card_ready;
    if(ready) {
        const sdmmc_card_t* card = &furi_hal_sd.card;
        info->capacity = (uint64_t)card->csd.capacity * card->csd.sector_size;
        info->block_size = SD_BLOCK_SIZE;
        info->logical_block_count = card->csd.capacity;
        info->logical_block_size = card->csd.sector_size;
        info->manufacturer_id = card->cid.mfg_id;
        info->oem_id[0] = card->cid.oem_id >> 8;
        info->oem_id[1] = card->cid.oem_id & 0xFF;
        strlcpy(info->product_name, card->cid.name, sizeof(info->product_name));
        info->product_revision_major = card->cid.revision >> 4;
        info->product_revision_minor = card->cid.revision & 0xF;
        info->product_serial_number = card->cid.serial;
        info->manufacturing_month = card->cid.date & 0xF;
        info->manufacturing_year = (card->cid.date >> 4) + 2000;
    }
    furi_hal_sd_unlock();

    return ready ? FuriStatusOk : FuriStatusError;
}

FuriStatus furi_hal_sd_get_card_state(void) {
    furi_hal_sd_lock();
    const bool ready = furi_hal_sd.card_ready;
    furi_hal_sd_unlock();
    return ready ? FuriStatusOk : FuriStatusError;
}
