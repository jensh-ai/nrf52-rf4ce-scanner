/*
 * USB HID function (legacy device stack): a keyboard (report ID 1) and a
 * consumer control (report ID 2) for the keys of a paired remote. Reports
 * from keys.c are queued and sent one at a time from the main loop.
 */
#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/usb/class/usb_hid.h>
#include <zephyr/usb/usb_device.h>

#include "hid.h"
#include "keys.h"
#include "usb_serial.h"

#define QUEUE_LEN	16
#define BUSY_MAX_MS	100	/* give up on a report the host never fetched */

static const uint8_t report_desc[] = {
	0x05, 0x01, 0x09, 0x06, 0xa1, 0x01,	/* Generic desktop, keyboard */
	0x85, KEYS_REPORT_KEYBOARD,
	0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7,	/* modifiers E0-E7 */
	0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
	0x75, 0x08, 0x95, 0x01, 0x81, 0x01,	/* reserved byte */
	0x05, 0x07, 0x19, 0x00, 0x2a, 0xff, 0x00,	/* 6 usages 0-255 */
	0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x06, 0x81, 0x00,
	0xc0,
	0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01,	/* Consumer control */
	0x85, KEYS_REPORT_CONSUMER,
	0x19, 0x00, 0x2a, 0xff, 0x03,		/* one usage 0-0x3ff */
	0x15, 0x00, 0x26, 0xff, 0x03, 0x75, 0x10, 0x95, 0x01, 0x81, 0x00,
	0xc0,
};

struct report {
	uint8_t len;
	uint8_t data[KEYS_KEYBOARD_LEN];
};

K_MSGQ_DEFINE(hid_queue, sizeof(struct report), QUEUE_LEN, 1);
static const struct device *hid_dev;
static atomic_t busy;
static int64_t busy_since;
static bool enabled = true;

static void in_ready(const struct device *dev)
{
	ARG_UNUSED(dev);
	atomic_clear(&busy);
}

static const struct hid_ops ops = {
	.int_in_ready = in_ready,
};

int hid_init(void)
{
	hid_dev = device_get_binding("HID_0");
	if (!hid_dev)
		return -ENODEV;
	usb_hid_register_device(hid_dev, report_desc, sizeof(report_desc), &ops);
	return usb_hid_init(hid_dev);
}

void hid_send(const uint8_t *report, size_t len)
{
	struct report r = { .len = (uint8_t)len };

	if (!enabled || !hid_dev || len > sizeof(r.data))
		return;
	memcpy(r.data, report, len);
	k_msgq_put(&hid_queue, &r, K_NO_WAIT);	/* full: drop */
}

static void report_line(const struct report *r, int err)
{
	char text[2 * KEYS_KEYBOARD_LEN + 1];

	for (size_t i = 0; i < r->len; i++)
		snprintk(text + 2 * i, 3, "%02x", r->data[i]);
	text[2 * r->len] = '\0';
	usb_serial_printf("# hid report=%s err=%d", text, err);
}

void hid_poll(void)
{
	struct report r;
	int err;

	if (atomic_get(&busy) && k_uptime_get() - busy_since < BUSY_MAX_MS)
		return;
	if (k_msgq_get(&hid_queue, &r, K_NO_WAIT))
		return;
	atomic_set(&busy, 1);
	busy_since = k_uptime_get();
	err = hid_int_ep_write(hid_dev, r.data, r.len, NULL);
	if (err)
		atomic_clear(&busy);
	report_line(&r, err);
}

void hid_set_enabled(bool on)
{
	static const uint8_t keyboard_up[KEYS_KEYBOARD_LEN] = { KEYS_REPORT_KEYBOARD };
	static const uint8_t consumer_up[KEYS_CONSUMER_LEN] = { KEYS_REPORT_CONSUMER };

	if (on == enabled)
		return;
	if (!on) {
		/* Nothing may stay pressed on the host. */
		k_msgq_purge(&hid_queue);
		keys_reset();
		hid_send(keyboard_up, sizeof(keyboard_up));
		hid_send(consumer_up, sizeof(consumer_up));
	}
	enabled = on;
}

bool hid_is_enabled(void)
{
	return enabled;
}
