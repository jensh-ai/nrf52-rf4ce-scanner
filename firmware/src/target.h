/*
 * RF4CE target ("box") mode: answers discovery and pair requests of a
 * controller (remote), sends the key seeds, verifies the link key with the
 * controller's ping and decrypts its frames. Described in
 * docs/protocols/rf4ce.md, commands in docs/protocol.md.
 */

#ifndef TARGET_H
#define TARGET_H

#include <stdbool.h>
#include <stdint.h>

#include "radio.h"

void target_init(void);
int target_on(uint8_t channel);
void target_off(void);
bool target_is_on(void);
/* Accept discovery and pair requests for the given time. */
void target_open_pairing(uint32_t seconds);
void target_forget(void);
void target_report(void);
/* Called for every received frame. May transmit (blocks while it does). */
void target_handle(const struct rx_frame *frame);

#endif /* TARGET_H */
