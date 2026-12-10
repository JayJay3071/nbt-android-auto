/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 JayJay3071 and the NBT Android Auto contributors */
/* test-only; never part of a build for the car.
 *
 * Host stand-in for the QNX <sys/usbdi.h>: only the declarations cp_usb.c uses. The signatures follow the calls in
 * cp_usb.c. The constant values are host placeholders, not the QNX ones. Implemented by test/fake_usbdi.c.
 */
#ifndef SHIM_SYS_USBDI_H
#define SHIM_SYS_USBDI_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifndef EOK
#define EOK 0
#endif

typedef uint32_t _Uint32t;

struct usbd_connection;
struct usbd_device;
struct usbd_pipe;
struct usbd_urb;
struct usbd_desc_node;

typedef struct {
    unsigned vendor, device, dclass, subclass, protocol;
} usbd_device_ident_t;

typedef struct {
    usbd_device_ident_t ident;
    unsigned devno, path, config, iface, alternate;
} usbd_device_instance_t;

typedef struct usbd_funcs {
    unsigned nentries;
    void (*insertion)(struct usbd_connection*, usbd_device_instance_t*);
    void (*removal)(struct usbd_connection*, usbd_device_instance_t*);
} usbd_funcs_t;

typedef struct {
    unsigned vusb, vusbd;
    usbd_device_ident_t* ident;
    usbd_funcs_t* funcs;
    unsigned connect_wait;
} usbd_connect_parm_t;

typedef struct {
    uint8_t bLength, bDescriptorType;
    uint8_t bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol;
    struct {
        uint8_t bmAttributes, bEndpointAddress;
    } endpoint;
} usbd_descriptors_t;

typedef usbd_descriptors_t usbd_interface_descriptor_t;

#define _USBDI_NFUNCS 2
#define USB_VERSION 1
#define USBD_VERSION 1
#define USBD_CONNECT_WILDCARD 0xffffu
#define USBD_TIME_INFINITY 0xffffffffu
#define URB_DIR_IN 1u
#define URB_DIR_OUT 2u
#define URB_SHORT_XFER_OK 4u
#define USB_DESC_DEVICE 1
#define USB_DESC_ENDPOINT 5
#define USB_TYPE_VENDOR 0x40
#define USB_RECIPIENT_DEVICE 0
#define USB_DIRECTION_HOST 0

int usbd_connect(usbd_connect_parm_t* parm, struct usbd_connection** conn);
int usbd_disconnect(struct usbd_connection* conn);
int usbd_attach(struct usbd_connection* conn, usbd_device_instance_t* inst, size_t flags, struct usbd_device** dev);
int usbd_detach(struct usbd_device* dev);
usbd_descriptors_t* usbd_parse_descriptors(struct usbd_device* dev, struct usbd_desc_node* node, uint8_t type,
                                           uint8_t index, struct usbd_desc_node** out);
usbd_descriptors_t* usbd_configuration_descriptor(struct usbd_device* dev, uint8_t cfg, struct usbd_desc_node** out);
usbd_interface_descriptor_t* usbd_interface_descriptor(struct usbd_device* dev, uint8_t cfg, uint8_t ifc, uint8_t alt,
                                                       struct usbd_desc_node** out);
int usbd_open_pipe(struct usbd_device* dev, usbd_descriptors_t* d, struct usbd_pipe** pipe);
int usbd_close_pipe(struct usbd_pipe* pipe);
int usbd_abort_pipe(struct usbd_pipe* pipe);
struct usbd_urb* usbd_alloc_urb(void* arg);
int usbd_free_urb(struct usbd_urb* urb);
void* usbd_alloc(size_t size);
int usbd_free(void* p);
void usbd_setup_vendor(struct usbd_urb* urb, uint32_t flags, uint16_t request, uint8_t type, uint16_t value,
                       uint16_t index, void* buf, uint32_t len);
void usbd_setup_bulk(struct usbd_urb* urb, uint32_t flags, void* buf, uint32_t len);
void usbd_setup_interrupt(struct usbd_urb* urb, uint32_t flags, void* buf, uint32_t len);
int usbd_io(struct usbd_urb* urb, struct usbd_pipe* pipe, void (*cb)(struct usbd_urb*, struct usbd_pipe*, void*),
            void* arg, uint32_t timeout);
int usbd_urb_status(struct usbd_urb* urb, _Uint32t* status, _Uint32t* actual);
int usbd_select_config(struct usbd_device* dev, uint8_t cfg);
int usbd_select_interface(struct usbd_device* dev, uint8_t ifc, uint8_t alt);
const char* usbd_string(struct usbd_device* dev, uint8_t index, uint16_t lang);

#endif
