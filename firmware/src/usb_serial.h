/* USB CDC ACM serial port to the host. */

#ifndef USB_SERIAL_H
#define USB_SERIAL_H

#include <stdbool.h>
#include <stddef.h>

int usb_serial_init(void);
/* True while the host has the port open (DTR set). */
bool usb_serial_open(void);
/* Queue text for the host; returns false if it did not fit (dropped). */
bool usb_serial_write(const char *text, size_t len);
/* printf-style line for the host; a newline is appended. */
void usb_serial_printf(const char *fmt, ...);
/* Bytes free in the transmit buffer. */
size_t usb_serial_space(void);
/*
 * Next complete input line without the line end, NUL terminated.
 * Returns its length, or -EAGAIN if no complete line is buffered.
 */
int usb_serial_read_line(char *buf, size_t size);
/* True once the host opened the port at 1200 baud (bootloader request). */
bool usb_serial_touch_1200(void);

#endif /* USB_SERIAL_H */
