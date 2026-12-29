/**
 * @file pn532.h
 * PN532 NFC controller on the I2C bus that it shares with the gauge and the charger
 *
 * The bus is only taken for single transfers, never while the chip is busy. Not thread safe,
 * lib/nfc allows one user at a time.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Longest data of a normal frame, without the command code */
#define PN532_DATA_MAX (253)

typedef enum {
    Pn532CommandGetFirmwareVersion = 0x02,
    Pn532CommandReadRegister = 0x06,
    Pn532CommandWriteRegister = 0x08,
    Pn532CommandSetParameters = 0x12,
    Pn532CommandSamConfiguration = 0x14,
    Pn532CommandRfConfiguration = 0x32,
    Pn532CommandInCommunicateThru = 0x42,
    Pn532CommandTgGetInitiatorCommand = 0x88,
    Pn532CommandTgInitAsTarget = 0x8C,
    Pn532CommandTgResponseToInitiator = 0x90,
} Pn532Command;

/** First byte in the answer of the Pn532CommandIn* and Pn532CommandTg* commands */
typedef enum {
    Pn532StatusOk = 0x00,
    Pn532StatusTimeout = 0x01,
    Pn532StatusCrc = 0x02,
    Pn532StatusParity = 0x03,
    Pn532StatusBitCount = 0x04,
    Pn532StatusFraming = 0x05,
    Pn532StatusCollision = 0x06,
    Pn532StatusReleased = 0x29, /**< the reader has gone, in target mode */
} Pn532Status;

/** Registers of the contactless interface unit */
typedef enum {
    Pn532RegisterMode = 0x6301,
    Pn532RegisterTxMode = 0x6302,
    Pn532RegisterRxMode = 0x6303,
    Pn532RegisterTxAuto = 0x6305,
    Pn532RegisterManualRcv = 0x630D,
    Pn532RegisterControl = 0x633C,
    Pn532RegisterBitFraming = 0x633D,
} Pn532Register;

typedef struct {
    uint16_t address; /**< Pn532Register */
    uint8_t value;
} Pn532RegisterValue;

/** Called once at boot, leaves the chip switched off */
void pn532_init(void);

/** Wake the chip up
 *
 * @return false if it does not answer
 */
bool pn532_start(void);

/** Switch the chip and its field off */
void pn532_stop(void);

/** Version of the chip: IC, version, revision, support. Only while it is started. */
bool pn532_get_version(uint8_t version[4]);

/** Execute a command
 *
 * @param      command   Pn532Command
 * @param      tx        parameters
 * @param      tx_size   up to PN532_DATA_MAX
 * @param[out] rx        data of the answer, without the command code. Can be NULL.
 * @param[in,out] rx_size  size of rx, then of the data
 * @param      timeout   for the answer in milliseconds
 *
 * @return false if there was no valid answer
 */
bool pn532_command(
    uint8_t command,
    const uint8_t* tx,
    size_t tx_size,
    uint8_t* rx,
    size_t* rx_size,
    uint32_t timeout);

/** Make a running or the next pn532_command() with a long timeout return. From any thread. */
void pn532_abort(void);

bool pn532_write_registers(const Pn532RegisterValue* registers, size_t count);

bool pn532_read_register(uint16_t address, uint8_t* value);

/** Switch the field on or off */
bool pn532_set_field(bool on);

#ifdef __cplusplus
}
#endif
