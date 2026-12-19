/*
 * USB HID keyboard and consumer control next to the CDC ACM port (hid.c).
 */
#ifndef HID_H
#define HID_H

#include <stdbool.h>

/* Registers the HID function; call before usb_enable(). */
int hid_init(void);

/* Sends the next queued report once the previous one is delivered. */
void hid_poll(void);

/* Forwarding on/off (default on); off drops reports. */
void hid_set_enabled(bool on);
bool hid_is_enabled(void);

#endif
