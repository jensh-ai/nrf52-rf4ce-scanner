/*
 * Key presses from a paired remote as USB HID reports (keys.c). Pure logic,
 * built for the host tests; the reports go to hid_send() (hid.c).
 */
#ifndef KEYS_H
#define KEYS_H

#include <stddef.h>
#include <stdint.h>

/* Report IDs of hid.c's report descriptor. */
#define KEYS_REPORT_KEYBOARD	1	/* id, modifiers, reserved, 6 usages */
#define KEYS_REPORT_CONSUMER	2	/* id, 16-bit consumer usage (LE) */
#define KEYS_KEYBOARD_LEN	9
#define KEYS_CONSUMER_LEN	3

/* A ZRC key without repeat or release for this long is released. */
#define KEYS_ZRC_TIMEOUT_MS	500

/* Data frame body (NWK payload after the profile) from a paired controller. */
void keys_data(uint8_t profile, const uint8_t *body, size_t len);

/* Releases a ZRC key whose repeats stopped. Call regularly. */
void keys_poll(void);

/* Releases everything. */
void keys_reset(void);

/* Implemented by hid.c (and the host harness). */
void hid_send(const uint8_t *report, size_t len);

#endif
