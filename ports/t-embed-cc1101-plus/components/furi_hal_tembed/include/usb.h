/**
 * @file usb.h
 * Replaces lib/libusb_stm32/inc/usb.h, whose drivers only exist for STM32.
 * The USB types stay the same.
 */
#pragma once

#include <usbd_core.h>
#include <usb_std.h>

/* The name for the driver of the controller, see usbd_esp32s3_otgfs.h */
extern const struct usbd_driver usbd_esp32s3_otgfs;
#define usbd_hw usbd_esp32s3_otgfs
