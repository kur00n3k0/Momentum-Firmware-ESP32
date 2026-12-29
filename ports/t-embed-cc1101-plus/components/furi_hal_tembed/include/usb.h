/**
 * @file usb.h
 * Replaces lib/libusb_stm32/inc/usb.h, whose drivers only exist for STM32.
 * The USB types stay the same.
 */
#pragma once

#include <usbd_core.h>
#include <usb_std.h>
