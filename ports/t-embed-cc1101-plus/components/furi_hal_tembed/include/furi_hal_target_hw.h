#pragma once

#include <furi_hal_nfc.h>
#include <furi_hal_subghz.h>

/* From the CMSIS headers of the STM32, applications use them for their own flags */
#define SET_BIT(REG, BIT)   ((REG) |= (BIT))
#define CLEAR_BIT(REG, BIT) ((REG) &= ~(BIT))
#define READ_BIT(REG, BIT)  ((REG) & (BIT))
