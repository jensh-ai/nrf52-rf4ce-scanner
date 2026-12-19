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

#define TARGET_USER_LEN	15

/*
 * Values the discovery and pair responses announce instead of mirroring
 * the controller's request. Fields without has_* flag (num_prof 0) mirror.
 */
struct target_overrides {
	bool has_vendor;
	uint16_t vendor_id;
	uint8_t vendor_str[7];
	bool has_user;
	uint8_t user[TARGET_USER_LEN];
	bool has_caps;
	uint8_t caps;
	bool has_dev_type;
	uint8_t dev_type;
	uint8_t num_prof;
	uint8_t profiles[7];
};

void target_init(void);
int target_on(uint8_t channel);
void target_off(void);
bool target_is_on(void);
/* Accept discovery and pair requests for the given time. */
void target_open_pairing(uint32_t seconds);
void target_forget(void);
void target_set_overrides(const struct target_overrides *o);
void target_get_overrides(struct target_overrides *o);
void target_report(void);
/*
 * Try the built-in response variants one discovery round each, starting at
 * start; pairing stays open. A round ends after ROUND_GAP_MS without
 * discovery requests. Stops at the first pair request.
 */
int target_sweep(uint8_t start);
void target_sweep_stop(void);
/* Call regularly (main loop): detects the end of discovery rounds. */
void target_poll(void);
/* Called for every received frame. May transmit (blocks while it does). */
void target_handle(const struct rx_frame *frame);

#endif /* TARGET_H */
