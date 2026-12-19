/*
 * Vendor-specific USB interface for WebUSB (see vendor_link.h). Built on
 * the legacy device stack like the CDC ACM and HID classes; one bulk IN
 * transfer is in flight at a time and fed from a ring buffer.
 */

#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/ring_buffer.h>
#include <zephyr/usb/usb_device.h>
#include <usb_descriptor.h>

#include "vendor_link.h"

#define EP_MPS		64
#define TX_BUF_SIZE	8192
#define RX_BUF_SIZE	256
#define IN_EP_IDX	0
#define OUT_EP_IDX	1

RING_BUF_DECLARE(tx_ring, TX_BUF_SIZE);
RING_BUF_DECLARE(rx_ring, RX_BUF_SIZE);
static struct k_spinlock lock;
static uint8_t tx_chunk[EP_MPS];
static uint8_t rx_chunk[EP_MPS];
static bool link_open;
static bool tx_busy;
static bool configured;

USBD_CLASS_DESCR_DEFINE(primary, 0) struct {
	struct usb_if_descriptor if0;
	struct usb_ep_descriptor in_ep;
	struct usb_ep_descriptor out_ep;
} __packed vendor_desc = {
	.if0 = {
		.bLength = sizeof(struct usb_if_descriptor),
		.bDescriptorType = USB_DESC_INTERFACE,
		.bInterfaceNumber = 0,
		.bAlternateSetting = 0,
		.bNumEndpoints = 2,
		.bInterfaceClass = USB_BCC_VENDOR,
		.bInterfaceSubClass = 0,
		.bInterfaceProtocol = 0,
		.iInterface = 0,
	},
	.in_ep = {
		.bLength = sizeof(struct usb_ep_descriptor),
		.bDescriptorType = USB_DESC_ENDPOINT,
		.bEndpointAddress = AUTO_EP_IN,
		.bmAttributes = USB_DC_EP_BULK,
		.wMaxPacketSize = sys_cpu_to_le16(EP_MPS),
		.bInterval = 0,
	},
	.out_ep = {
		.bLength = sizeof(struct usb_ep_descriptor),
		.bDescriptorType = USB_DESC_ENDPOINT,
		.bEndpointAddress = AUTO_EP_OUT,
		.bmAttributes = USB_DC_EP_BULK,
		.wMaxPacketSize = sys_cpu_to_le16(EP_MPS),
		.bInterval = 0,
	},
};

static struct usb_ep_cfg_data vendor_eps[] = {
	{ .ep_cb = usb_transfer_ep_callback, .ep_addr = AUTO_EP_IN },
	{ .ep_cb = usb_transfer_ep_callback, .ep_addr = AUTO_EP_OUT },
};

static void start_tx(void);

static void tx_done(uint8_t ep, int size, void *priv)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	ARG_UNUSED(ep);
	ARG_UNUSED(size);
	ARG_UNUSED(priv);
	tx_busy = false;
	k_spin_unlock(&lock, key);
	start_tx();
}

/* Send the next chunk from the ring if no transfer is running. */
static void start_tx(void)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint32_t len;

	if (tx_busy || !link_open || !configured) {
		k_spin_unlock(&lock, key);
		return;
	}
	len = ring_buf_get(&tx_ring, tx_chunk, sizeof(tx_chunk));
	tx_busy = len > 0;
	k_spin_unlock(&lock, key);
	if (!len)
		return;
	if (usb_transfer(vendor_eps[IN_EP_IDX].ep_addr, tx_chunk, len, USB_TRANS_WRITE,
			 tx_done, NULL) < 0) {
		key = k_spin_lock(&lock);
		tx_busy = false;
		k_spin_unlock(&lock, key);
	}
}

static void rx_done(uint8_t ep, int size, void *priv)
{
	k_spinlock_key_t key;

	ARG_UNUSED(priv);
	if (size > 0) {
		key = k_spin_lock(&lock);
		/* Input beyond the buffer is dropped; commands are short. */
		ring_buf_put(&rx_ring, rx_chunk, (uint32_t)size);
		k_spin_unlock(&lock, key);
	}
	usb_transfer(ep, rx_chunk, sizeof(rx_chunk), USB_TRANS_READ, rx_done, NULL);
}

static void set_open(bool open)
{
	k_spinlock_key_t key = k_spin_lock(&lock);

	link_open = open;
	if (!open)
		ring_buf_reset(&tx_ring);
	k_spin_unlock(&lock, key);
	if (open)
		start_tx();
}

static int vendor_request(struct usb_setup_packet *setup, int32_t *len, uint8_t **data)
{
	ARG_UNUSED(data);
	if (setup->bRequest != VENDOR_LINK_REQ_OPEN ||
	    setup->wIndex != vendor_desc.if0.bInterfaceNumber ||
	    usb_reqtype_is_to_host(setup))
		return -ENOTSUP;
	set_open(setup->wValue & 0x01);
	*len = 0;
	return 0;
}

static void vendor_status(struct usb_cfg_data *cfg, enum usb_dc_status_code status,
	const uint8_t *param)
{
	ARG_UNUSED(cfg);
	ARG_UNUSED(param);

	switch (status) {
	case USB_DC_CONFIGURED:
		if (configured)
			break;
		configured = true;
		usb_transfer(vendor_eps[OUT_EP_IDX].ep_addr, rx_chunk, sizeof(rx_chunk),
			     USB_TRANS_READ, rx_done, NULL);
		break;
	case USB_DC_DISCONNECTED:
	case USB_DC_RESET:
		configured = false;
		tx_busy = false;
		set_open(false);
		break;
	default:
		break;
	}
}

USBD_DEFINE_CFG_DATA(vendor_link_config) = {
	.usb_device_description = NULL,
	.interface_descriptor = &vendor_desc.if0,
	.cb_usb_status = vendor_status,
	.interface = {
		.class_handler = NULL,
		.custom_handler = NULL,
		.vendor_handler = vendor_request,
	},
	.num_endpoints = ARRAY_SIZE(vendor_eps),
	.endpoint = vendor_eps,
};

bool vendor_link_open(void)
{
	return link_open && configured;
}

bool vendor_link_write(const char *text, size_t len)
{
	k_spinlock_key_t key = k_spin_lock(&lock);
	bool fits = link_open && ring_buf_space_get(&tx_ring) >= len;

	if (fits)
		ring_buf_put(&tx_ring, (const uint8_t *)text, (uint32_t)len);
	k_spin_unlock(&lock, key);
	if (fits)
		start_tx();
	return fits;
}

int vendor_link_read_line(char *buf, size_t size)
{
	uint8_t peek[RX_BUF_SIZE];
	k_spinlock_key_t key = k_spin_lock(&lock);
	uint32_t avail = ring_buf_peek(&rx_ring, peek, sizeof(peek));
	uint32_t i;

	for (i = 0; i < avail; i++) {
		if (peek[i] == '\n' || peek[i] == '\r')
			break;
	}
	if (i == avail) {
		if (avail == RX_BUF_SIZE)
			ring_buf_reset(&rx_ring);
		k_spin_unlock(&lock, key);
		return -EAGAIN;
	}
	ring_buf_get(&rx_ring, NULL, i + 1);
	k_spin_unlock(&lock, key);

	i = MIN(i, size - 1);
	memcpy(buf, peek, i);
	buf[i] = '\0';
	return (int)i;
}
