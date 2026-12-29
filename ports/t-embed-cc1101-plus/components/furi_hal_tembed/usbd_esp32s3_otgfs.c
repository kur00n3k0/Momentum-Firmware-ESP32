/* This file is based on lib/libusb_stm32/src/usbd_stm32f446_otgfs.c, which is part of the
 * Lightweight USB device Stack for STM32 microcontrollers
 *
 * Copyright ©2016 Dmitry Filimonchuk <dmitrystu[at]gmail[dot]com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *   http://www.apache.org/licenses/LICENSE-2.0
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * Changes for the ESP32-S3: it has the same USB core, but another transceiver, a newer
 * version of the core that wants its OUT endpoints armed for each packet, and less memory.
 */
#include "usbd_esp32s3_otgfs.h"

#include <furi.h>

#include <esp_mac.h>
#include <esp_private/usb_phy.h>
#include <hal/usb_serial_jtag_ll.h>
#include <soc/usb_dwc_struct.h>

#define MAX_EP        (5) /* IN endpoints with a buffer, with EP0 */
#define MAX_FIFO_SZ   (256) /* in words */
#define RX_FIFO_SZ    (64)
#define EP0_FIFO_SZ   (16)
#define FIFO_UNUSED   (0x200)
#define EP0_MAX_SETUP (3)

#define REG(offset) (*(volatile uint32_t*)((uintptr_t)&USB_DWC + (offset)))

#define GAHBCFG     REG(0x008)
#define GUSBCFG     REG(0x00C)
#define GRSTCTL     REG(0x010)
#define GINTSTS     REG(0x014)
#define GINTMSK     REG(0x018)
#define GRXSTSR     REG(0x01C)
#define GRXSTSP     REG(0x020)
#define GRXFSIZ     REG(0x024)
#define DIEPTXF0    REG(0x028)
#define DIEPTXF(ep) REG(0x100 + 4 * (ep)) /* from 1 */
#define DCFG        REG(0x800)
#define DCTL        REG(0x804)
#define DSTS        REG(0x808)
#define DIEPMSK     REG(0x810)
#define DOEPMSK     REG(0x814)
#define DAINTMSK    REG(0x81C)
#define DIEPCTL(ep)  REG(0x900 + 0x20 * (ep))
#define DIEPINT(ep)  REG(0x908 + 0x20 * (ep))
#define DIEPTSIZ(ep) REG(0x910 + 0x20 * (ep))
#define DTXFSTS(ep)  REG(0x918 + 0x20 * (ep))
#define DOEPCTL(ep)  REG(0xB00 + 0x20 * (ep))
#define DOEPINT(ep)  REG(0xB08 + 0x20 * (ep))
#define DOEPTSIZ(ep) REG(0xB10 + 0x20 * (ep))
#define PCGCCTL     REG(0xE00)
#define FIFO(ep)    REG(0x1000 * ((ep) + 1))

#define GAHBCFG_GINT      (1UL << 0)
#define GUSBCFG_PHYSEL    (1UL << 6)
#define GUSBCFG_TRDT(x)   ((x) << 10)
#define GRSTCTL_CSRST     (1UL << 0)
#define GRSTCTL_RXFFLSH   (1UL << 4)
#define GRSTCTL_TXFFLSH   (1UL << 5)
#define GRSTCTL_TXFNUM(x) ((uint32_t)(x) << 6)
#define GRSTCTL_AHBIDL    (1UL << 31)

#define GINT_RXFLVL  (1UL << 4)
#define GINT_USBSUSP (1UL << 11)
#define GINT_USBRST  (1UL << 12)
#define GINT_ENUMDNE (1UL << 13)
#define GINT_IEPINT  (1UL << 18)
#define GINT_OEPINT  (1UL << 19)
#define GINT_WKUINT  (1UL << 31)

#define GRXSTS_EPNUM(x)  ((x) & 0xF)
#define GRXSTS_BCNT(x)   (((x) >> 4) & 0x7FF)
#define GRXSTS_PKTSTS(x) (((x) >> 17) & 0xF)

#define PKTSTS_OUT        (2)
#define PKTSTS_OUT_DONE   (3)
#define PKTSTS_SETUP      (6)

#define DCFG_DSPD_FS (3UL << 0)
#define DCFG_DAD(x)  ((uint32_t)(x) << 4)
#define DCTL_SDIS    (1UL << 1)
#define DIEPINT_XFRC (1UL << 0)
#define DOEPINT_STUP (1UL << 3)

#define EPCTL_USBAEP  (1UL << 15)
#define EPCTL_TYPE(x) ((uint32_t)(x) << 18)
#define EPCTL_STALL   (1UL << 21)
#define EPCTL_TXF(x)  ((uint32_t)(x) << 22)
#define EPCTL_CNAK    (1UL << 26)
#define EPCTL_SNAK    (1UL << 27)
#define EPCTL_SD0PID  (1UL << 28)
#define EPCTL_EPDIS   (1UL << 30)
#define EPCTL_EPENA   (1UL << 31)

#define EPTSIZ_PACKETS(x) ((uint32_t)(x) << 19)
#define EPTSIZ_SETUPS(x)  ((uint32_t)(x) << 29)

static usb_phy_handle_t otg_phy;
static uint16_t otg_out_size[MAX_EP];
static uint32_t otg_setup[2];
static bool otg_setup_ready;
static bool otg_awake;

static void flush(uint32_t request) {
    GRSTCTL = request;
    while(GRSTCTL & (GRSTCTL_RXFFLSH | GRSTCTL_TXFFLSH)) {
    }
}

static uint32_t getinfo(void) {
    if(!otg_phy) return USBD_HW_ADDRFST;
    if(DCTL & DCTL_SDIS) return USBD_HW_ADDRFST | USBD_HW_ENABLED;
    return USBD_HW_ADDRFST | USBD_HW_ENABLED | USBD_HW_SPEED_FS;
}

/** Ready for the next packet */
static void arm_out(uint8_t ep) {
    DOEPTSIZ(ep) = EPTSIZ_PACKETS(1) | otg_out_size[ep] |
                   (ep == 0 ? EPTSIZ_SETUPS(EP0_MAX_SETUP) : 0);
    DOEPCTL(ep) |= EPCTL_EPENA | EPCTL_CNAK;
}

static void ep_setstall(uint8_t ep, bool stall) {
    const bool in = ep & 0x80;
    ep &= 0x7F;
    volatile uint32_t* ctl = in ? &DIEPCTL(ep) : &DOEPCTL(ep);
    uint32_t value = *ctl;
    if(!(value & EPCTL_USBAEP)) return;
    if(stall) {
        value |= EPCTL_STALL;
    } else {
        value &= ~EPCTL_STALL;
        value |= EPCTL_SD0PID | (in ? EPCTL_SNAK : EPCTL_CNAK);
    }
    *ctl = value;
}

static bool ep_isstalled(uint8_t ep) {
    return ((ep & 0x80) ? DIEPCTL(ep & 0x7F) : DOEPCTL(ep)) & EPCTL_STALL;
}

void usbd_esp32s3_otgfs_release_port(void) {
    usb_serial_jtag_ll_phy_enable_external(false);
    usb_serial_jtag_ll_phy_enable_pad(true);
}

static void enable(bool enable) {
    if(enable == (otg_phy != NULL)) return;

    if(!enable) {
        GAHBCFG = 0;
        DCTL |= DCTL_SDIS;
        furi_check(usb_del_phy(otg_phy) == ESP_OK);
        otg_phy = NULL;
        usbd_esp32s3_otgfs_release_port();
        return;
    }

    const usb_phy_config_t config = {
        .controller = USB_PHY_CTRL_OTG,
        .target = USB_PHY_TARGET_INT,
        .otg_mode = USB_OTG_MODE_DEVICE,
        .otg_speed = USB_PHY_SPEED_FULL,
    };
    furi_check(usb_new_phy(&config, &otg_phy) == ESP_OK);

    while(!(GRSTCTL & GRSTCTL_AHBIDL)) {
    }
    GRSTCTL |= GRSTCTL_CSRST;
    while(GRSTCTL & GRSTCTL_CSRST) {
    }
    while(!(GRSTCTL & GRSTCTL_AHBIDL)) {
    }

    PCGCCTL = 0;
    DCTL |= DCTL_SDIS;
    GUSBCFG = GUSBCFG_PHYSEL | GUSBCFG_TRDT(5);
    DCFG = DCFG_DSPD_FS;

    GRXFSIZ = RX_FIFO_SZ;
    DIEPTXF0 = RX_FIFO_SZ | (EP0_FIFO_SZ << 16);
    for(uint8_t ep = 1; ep < MAX_EP; ep++) {
        DIEPTXF(ep) = FIFO_UNUSED | (EP0_FIFO_SZ << 16);
    }

    otg_awake = false;
    otg_setup_ready = false;
    DAINTMSK = 0;
    DIEPMSK = DIEPINT_XFRC;
    DOEPMSK = DOEPINT_STUP; /* the rest of the reception is handled with the FIFO */
    GINTMSK = GINT_USBRST | GINT_ENUMDNE | GINT_USBSUSP | GINT_WKUINT | GINT_IEPINT |
              GINT_OEPINT | GINT_RXFLVL;
    GINTSTS = 0xFFFFFFFF;
    GAHBCFG = GAHBCFG_GINT;
}

static uint8_t connect(bool connect) {
    if(!otg_phy) return usbd_lane_unk;
    if(connect) {
        DCTL &= ~DCTL_SDIS;
    } else {
        DCTL |= DCTL_SDIS;
    }
    return usbd_lane_unk;
}

static void setaddr(uint8_t address) {
    DCFG = (DCFG & ~DCFG_DAD(0x7F)) | DCFG_DAD(address);
}

static bool set_tx_fifo(uint8_t ep, uint16_t size) {
    uint32_t start = RX_FIFO_SZ + EP0_FIFO_SZ;
    for(uint8_t i = 1; i < MAX_EP; i++) {
        const uint32_t other = DIEPTXF(i);
        if((other & 0xFFFF) >= FIFO_UNUSED) continue;
        const uint32_t end = (other & 0xFFFF) + (other >> 16);
        if(end > start) start = end;
    }
    uint32_t words = (size + 3) / 4;
    if(words < 16) words = 16;
    if(start + words > MAX_FIFO_SZ) return false;
    DIEPTXF(ep) = start | (words << 16);
    return true;
}

static bool ep_config(uint8_t ep, uint8_t eptype, uint16_t epsize) {
    if(ep == 0) {
        uint32_t code = 0;
        if(epsize <= 8) {
            epsize = 8;
            code = 3;
        } else if(epsize <= 16) {
            epsize = 16;
            code = 2;
        } else if(epsize <= 32) {
            epsize = 32;
            code = 1;
        } else {
            epsize = 64;
        }
        DAINTMSK |= 0x10001UL;
        DIEPCTL(0) = code | EPCTL_SNAK;
        otg_out_size[0] = epsize;
        DOEPCTL(0) = code;
        arm_out(0);
        return true;
    }

    const bool in = ep & 0x80;
    ep &= 0x7F;
    if(ep >= MAX_EP) return false;
    uint32_t type;
    switch(eptype) {
    case USB_EPTYPE_ISOCHRONUS:
        return false; /* not used by any interface */
    case USB_EPTYPE_BULK:
    case USB_EPTYPE_BULK | USB_EPTYPE_DBLBUF:
        type = 2;
        break;
    default:
        type = 3;
        break;
    }

    const uint32_t value = EPCTL_USBAEP | EPCTL_SD0PID | EPCTL_TYPE(type) | epsize;
    if(in) {
        if(!set_tx_fifo(ep, epsize)) return false;
        DAINTMSK |= 1UL << ep;
        DIEPCTL(ep) = value | EPCTL_SNAK | EPCTL_TXF(ep);
    } else {
        otg_out_size[ep] = epsize;
        DOEPCTL(ep) = value;
        arm_out(ep);
    }
    return true;
}

static void ep_deconfig(uint8_t ep) {
    ep &= 0x7F;
    DAINTMSK &= ~(0x10001UL << ep);
    /* EP0 can not be switched off, the bits have no effect there */
    if(DIEPCTL(ep) & EPCTL_EPENA) DIEPCTL(ep) |= EPCTL_EPDIS | EPCTL_SNAK;
    DIEPCTL(ep) &= ~EPCTL_USBAEP;
    flush(GRSTCTL_TXFFLSH | GRSTCTL_TXFNUM(ep));
    DIEPINT(ep) = 0xFF;
    if(ep > 0) {
        DIEPTXF(ep) = FIFO_UNUSED | (EP0_FIFO_SZ << 16);
        if(DOEPCTL(ep) & EPCTL_EPENA) DOEPCTL(ep) |= EPCTL_EPDIS | EPCTL_SNAK;
        DOEPCTL(ep) &= ~EPCTL_USBAEP;
    }
    DOEPINT(ep) = 0xFF;
}

static int32_t ep_read(uint8_t ep, void* buffer, uint16_t size) {
    ep &= 0x7F;
    if(ep == 0 && otg_setup_ready) {
        otg_setup_ready = false;
        if(size > sizeof(otg_setup)) size = sizeof(otg_setup);
        memcpy(buffer, otg_setup, size);
        return size;
    }
    if(!(GINTSTS & GINT_RXFLVL)) return -1;
    if(GRXSTS_EPNUM(GRXSTSR) != ep) return -1;

    const uint32_t length = GRXSTS_BCNT(GRXSTSP);
    uint32_t word = 0;
    for(uint32_t i = 0; i < length; i++) {
        if((i & 3) == 0) word = FIFO(0);
        if(i < size) ((uint8_t*)buffer)[i] = word;
        word >>= 8;
    }
    /* The endpoint is armed again when the core reports the end of the packet */
    return length < size ? length : size;
}

static int32_t ep_write(uint8_t ep, const void* buffer, uint16_t size) {
    ep &= 0x7F;
    if(!otg_phy) return -1;
    if((DTXFSTS(ep) & 0xFFFF) < (size + 3u) / 4) return -1;
    if(ep != 0 && (DIEPCTL(ep) & EPCTL_EPENA)) return -1;

    DIEPTSIZ(ep) = EPTSIZ_PACKETS(1) | size;
    DIEPCTL(ep) = (DIEPCTL(ep) & ~EPCTL_STALL) | EPCTL_EPENA | EPCTL_CNAK;

    const uint8_t* bytes = buffer;
    uint32_t word = 0;
    for(uint32_t i = 0; i < size; i++) {
        word |= (uint32_t)bytes[i] << ((i & 3) * 8);
        if((i & 3) == 3 || i + 1 == size) {
            FIFO(ep) = word;
            word = 0;
        }
    }
    return size;
}

static uint16_t get_frame(void) {
    return (DSTS >> 8) & 0x3FFF;
}

/* One event per call, the interrupt stays active until there are no more */
static void evt_poll(usbd_device* dev, usbd_evt_callback callback) {
    const uint32_t status = GINTSTS & GINTMSK;
    if(status & GINT_USBRST) {
        GINTSTS = GINT_USBRST;
        for(uint8_t ep = 0; ep < MAX_EP; ep++) {
            ep_deconfig(ep);
        }
        flush(GRSTCTL_RXFFLSH);
        dev->status.device_state = usbd_state_default;
        otg_awake = false;
    } else if(status & GINT_ENUMDNE) {
        GINTSTS = GINT_ENUMDNE;
        callback(dev, usbd_evt_reset, 0);
    } else if(status & GINT_RXFLVL) {
        const uint32_t packet = GRXSTSR;
        const uint8_t ep = GRXSTS_EPNUM(packet);
        switch(GRXSTS_PKTSTS(packet)) {
        case PKTSTS_SETUP:
            /* The answer has to wait for the end of the setup stage, see below. If there are
             * several packets the last one counts. */
            (void)GRXSTSP;
            otg_setup[0] = FIFO(0);
            otg_setup[1] = FIFO(0);
            break;
        case PKTSTS_OUT:
            callback(dev, usbd_evt_eprx, ep);
            /* Nobody took it, make room for the next one */
            if((GINTSTS & GINT_RXFLVL) && GRXSTSR == packet) ep_read(ep, NULL, 0);
            break;
        case PKTSTS_OUT_DONE:
            (void)GRXSTSP;
            if(ep < MAX_EP) arm_out(ep);
            break;
        default:
            (void)GRXSTSP;
            break;
        }
    } else if(status & GINT_OEPINT) {
        /* End of the setup stage. It has disabled the OUT endpoint, which is needed again for
         * the data or the status that follows. PKTSTS_SETUP_DONE does not always come. */
        DOEPINT(0) = DOEPINT_STUP;
        otg_setup_ready = true;
        callback(dev, usbd_evt_epsetup, 0);
        otg_setup_ready = false;
        arm_out(0);
    } else if(status & GINT_IEPINT) {
        for(uint8_t ep = 0; ep < MAX_EP; ep++) {
            if(DIEPINT(ep) & DIEPINT_XFRC) {
                DIEPINT(ep) = DIEPINT_XFRC;
                callback(dev, usbd_evt_eptx, ep | 0x80);
                break;
            }
        }
    } else if(status & GINT_USBSUSP) {
        GINTSTS = GINT_USBSUSP;
        otg_awake = false;
        callback(dev, usbd_evt_susp, 0);
    } else if(status & GINT_WKUINT) {
        GINTSTS = GINT_WKUINT;
    }

    /* The STM32 reports a wake-up at the start of each connection, and the interfaces take it
     * for "connected". This core does not. Report it when the host is ready to use them. */
    if(!otg_awake && dev->status.device_state == usbd_state_configured &&
       !(status & GINT_USBSUSP)) {
        otg_awake = true;
        callback(dev, usbd_evt_wkup, 0);
    }
}

static uint16_t get_serialno_desc(void* buffer) {
    struct usb_string_descriptor* descriptor = buffer;
    uint8_t mac[6];
    furi_check(esp_efuse_mac_get_default(mac) == ESP_OK);
    for(size_t i = 0; i < sizeof(mac) * 2; i++) {
        const uint8_t digit = (mac[i / 2] >> (i % 2 ? 0 : 4)) & 0xF;
        descriptor->wString[i] = digit + (digit < 10 ? '0' : 'A' - 10);
    }
    descriptor->bDescriptorType = USB_DTYPE_STRING;
    descriptor->bLength = 2 + sizeof(mac) * 2 * 2;
    return descriptor->bLength;
}

const struct usbd_driver usbd_esp32s3_otgfs = {
    .getinfo = getinfo,
    .enable = enable,
    .connect = connect,
    .setaddr = setaddr,
    .ep_config = ep_config,
    .ep_deconfig = ep_deconfig,
    .ep_read = ep_read,
    .ep_write = ep_write,
    .ep_setstall = ep_setstall,
    .ep_isstalled = ep_isstalled,
    .poll = evt_poll,
    .frame_no = get_frame,
    .get_serialno_desc = get_serialno_desc,
};
