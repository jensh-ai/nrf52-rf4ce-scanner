/*
 * Vendor-specific USB interface (class 0xFF, two bulk endpoints) carrying
 * the same line protocol as the CDC ACM port. No operating system binds a
 * driver to it, so browsers can claim it over WebUSB where the CDC port is
 * taken by the kernel (Android, desktop Linux).
 *
 * The host opens and closes the link with the vendor control request
 * VENDOR_LINK_REQ_OPEN (wValue 1 / 0, wIndex = interface number), like DTR
 * on the serial port. Output is only queued while the link is open.
 */

#ifndef VENDOR_LINK_H
#define VENDOR_LINK_H

#include <stdbool.h>
#include <stddef.h>

#define VENDOR_LINK_REQ_OPEN	0x01

bool vendor_link_open(void);
/* Queue output; returns false if it did not fit (dropped). */
bool vendor_link_write(const char *text, size_t len);
/* Next complete input line, as usb_serial_read_line(). */
int vendor_link_read_line(char *buf, size_t size);

#endif /* VENDOR_LINK_H */
