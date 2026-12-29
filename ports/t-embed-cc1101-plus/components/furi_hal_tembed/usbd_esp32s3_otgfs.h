/**
 * @file usbd_esp32s3_otgfs.h
 * Driver of lib/libusb_stm32 for the USB OTG controller of the ESP32-S3
 *
 * enable() takes the connector away from the USB Serial/JTAG controller, or gives it back.
 */
#pragma once

#include "usb.h"

extern const struct usbd_driver usbd_esp32s3_otgfs;

/** Connect the port to the USB Serial/JTAG controller, whatever state it is in */
void usbd_esp32s3_otgfs_release_port(void);
